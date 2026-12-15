#include "tab_table.h"

#include <stdint.h>
#include <string.h>

typedef struct list
{
    size_t first, count;
    uint64_t hash;
} list;

/* The engine's own lists (litryn_tab_table.h). An end stop's length is a share of the measure,
 * none for the measure itself (tab_stop.h). */
static const litryn_tab_stop line_end[] = {
    {.at_denominator = 1, .align = LITRYN_TAB_ALIGN_END, .end = true}};
static const unsigned char dots[] = {'.', ' '};
static const litryn_tab_stop line_end_dots[] = {{.at_denominator = 1,
                                                 .align = LITRYN_TAB_ALIGN_END,
                                                 .end = true,
                                                 .leader_length = sizeof(dots)}};
static const litryn_tab_stop equation[] = {
    {.at_numerator = 1, .at_denominator = 2, .align = LITRYN_TAB_ALIGN_CENTER, .end = true},
    {.at_denominator = 1, .align = LITRYN_TAB_ALIGN_END, .end = true}};
static const litryn_tab_stop equation_end[] = {
    {.at_numerator = 1, .at_denominator = 1, .align = LITRYN_TAB_ALIGN_END, .end = true},
    {.at_denominator = 1, .align = LITRYN_TAB_ALIGN_END, .end = true}};

static uint64_t mix(uint64_t hash, uint64_t word)
{
    for (unsigned k = 0; k < 8; ++k)
    {
        hash = (hash ^ (word >> (8 * k) & 0xffu)) * UINT64_C(0x100000001b3);
    }
    return hash;
}

static uint64_t hash_of(const litryn_tab_stops *s)
{
    uint64_t hash = mix(UINT64_C(0xcbf29ce484222325), s->count);
    for (size_t i = 0; i < s->count; ++i)
    {
        const litryn_tab_stop *t = &s->stop[i];
        hash = mix(hash, t->at_numerator);
        hash = mix(hash, t->at_denominator);
        hash = mix(hash, (uint64_t)t->align << 1 | (uint64_t)t->end);
        hash = mix(hash, t->leader_length);
        for (size_t k = 0; k < t->leader_length; ++k)
        {
            hash = (hash ^ s->text[t->leader + k]) * UINT64_C(0x100000001b3);
        }
    }
    return hash;
}

static bool same_stops(const litryn_tab_stops *a, const litryn_tab_stops *b)
{
    if (a->count != b->count)
    {
        return false;
    }
    for (size_t i = 0; i < a->count; ++i)
    {
        const litryn_tab_stop *x = &a->stop[i], *y = &b->stop[i];
        if (x->at_numerator != y->at_numerator || x->at_denominator != y->at_denominator ||
            x->align != y->align || x->end != y->end || x->leader_length != y->leader_length ||
            (x->leader_length &&
             memcmp(a->text + x->leader, b->text + y->leader, x->leader_length)))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_tab_table_init(litryn_tab_table *table, litryn_allocator allocator)
{
    if (!table || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *table = (litryn_tab_table){.allocator = allocator};
    litryn_result status =
        litryn_vector_init(&table->lists, allocator, sizeof(list), _Alignof(list));
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&table->stops, allocator, sizeof(litryn_tab_stop),
                                    _Alignof(litryn_tab_stop));
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&table->text, allocator, 1, 1);
    }
    return status;
}

void litryn_tab_table_destroy(litryn_tab_table *table)
{
    if (!table)
    {
        return;
    }
    litryn_vector_destroy(&table->lists);
    litryn_vector_destroy(&table->stops);
    litryn_vector_destroy(&table->text);
    if (table->slots)
    {
        litryn_deallocate(table->allocator, table->slots, table->slot_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    table->slots = NULL;
    table->slot_count = 0;
}

/* The slot list `index` hashes to, probing past the others. */
static size_t place(size_t *slots, size_t count, uint64_t hash)
{
    size_t k = (size_t)hash & (count - 1);
    while (slots[k])
    {
        k = (k + 1) & (count - 1);
    }
    return k;
}

/* Room in the slots for `wanted` lists, at most half full. */
static litryn_result room(litryn_tab_table *t, size_t wanted)
{
    if (!wanted || (t->slot_count && wanted <= t->slot_count / 2))
    {
        return LITRYN_OK;
    }
    size_t count = t->slot_count ? t->slot_count : 8;
    while (wanted > count / 2)
    {
        if (count > SIZE_MAX / 2 / sizeof(size_t))
        {
            return LITRYN_ERROR_LIMIT;
        }
        count *= 2;
    }
    size_t *slots = NULL;
    const litryn_result status =
        litryn_allocate(t->allocator, count * sizeof(size_t), _Alignof(size_t), (void **)&slots);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(slots, 0, count * sizeof(size_t));
    const list *lists = t->lists.data;
    for (size_t i = 0; i < t->lists.length; ++i)
    {
        slots[place(slots, count, lists[i].hash)] = i + 1;
    }
    if (t->slots)
    {
        litryn_deallocate(t->allocator, t->slots, t->slot_count * sizeof(size_t), _Alignof(size_t));
    }
    t->slots = slots;
    t->slot_count = count;
    return LITRYN_OK;
}

litryn_result litryn_tab_table_copy(litryn_tab_table *into, const litryn_tab_table *from)
{
    if (!into || !from || into->lists.length || into->stops.length || into->text.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_vector_reserve_exact(&into->lists, from->lists.length);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&into->stops, from->stops.length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&into->text, from->text.length);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* The slots before the records, so a failure leaves `into` empty. */
    status = room(into, from->lists.length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    (void)litryn_vector_append(&into->lists, from->lists.data, from->lists.length);
    (void)litryn_vector_append(&into->stops, from->stops.data, from->stops.length);
    (void)litryn_vector_append(&into->text, from->text.data, from->text.length);
    if (into->slot_count)
    {
        memset(into->slots, 0, into->slot_count * sizeof(size_t));
        const list *lists = into->lists.data;
        for (size_t i = 0; i < into->lists.length; ++i)
        {
            into->slots[place(into->slots, into->slot_count, lists[i].hash)] = i + 1;
        }
    }
    return LITRYN_OK;
}

static litryn_tab_stops built_in(size_t handle)
{
    switch (handle)
    {
        case LITRYN_TAB_LIST_LINE_END:
            return (litryn_tab_stops){.stop = line_end, .count = 1};
        case LITRYN_TAB_LIST_LINE_END_DOTS:
            return (litryn_tab_stops){.stop = line_end_dots, .count = 1, .text = dots};
        case LITRYN_TAB_LIST_EQUATION:
            return (litryn_tab_stops){.stop = equation, .count = 2};
        case LITRYN_TAB_LIST_EQUATION_END:
            return (litryn_tab_stops){.stop = equation_end, .count = 2};
        default:
            return (litryn_tab_stops){0};
    }
}

bool litryn_tab_table_stops(const litryn_tab_table *table, litryn_tab_held held,
                            litryn_tab_stops *out)
{
    *out = (litryn_tab_stops){0};
    if (held.list < LITRYN_TAB_LIST_BUILT_IN)
    {
        *out = built_in(held.list);
    }
    else if (table && held.list - LITRYN_TAB_LIST_BUILT_IN < table->lists.length)
    {
        const list *l = &((const list *)table->lists.data)[held.list - LITRYN_TAB_LIST_BUILT_IN];
        *out = (litryn_tab_stops){.stop = (const litryn_tab_stop *)table->stops.data + l->first,
                                  .count = l->count,
                                  .text = table->text.data};
    }
    else
    {
        return false;
    }
    out->size_numerator = held.size_numerator;
    out->size_denominator = held.size_denominator;
    return true;
}

litryn_result litryn_tab_table_intern(litryn_tab_table *table, const litryn_tab_stops *s,
                                      size_t *handle)
{
    if (!table || !s || !handle || (s->count && !s->stop))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its leaders' bytes, before any is read. */
    size_t bytes = 0;
    for (size_t i = 0; i < s->count; ++i)
    {
        if (s->stop[i].leader_length > SIZE_MAX - bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        bytes += s->stop[i].leader_length;
    }
    for (size_t k = LITRYN_TAB_LIST_NONE; k < LITRYN_TAB_LIST_BUILT_IN; ++k)
    {
        const litryn_tab_stops b = built_in(k);
        if (same_stops(&b, s))
        {
            *handle = k;
            return LITRYN_OK;
        }
    }
    const uint64_t hash = hash_of(s);
    const list *lists = table->lists.data;
    for (size_t k = table->slot_count ? (size_t)hash & (table->slot_count - 1) : 0;
         table->slot_count && table->slots[k]; k = (k + 1) & (table->slot_count - 1))
    {
        const list *l = &lists[table->slots[k] - 1];
        const litryn_tab_stops held = {.stop =
                                           (const litryn_tab_stop *)table->stops.data + l->first,
                                       .count = l->count,
                                       .text = table->text.data};
        if (l->hash == hash && same_stops(&held, s))
        {
            *handle = LITRYN_TAB_LIST_BUILT_IN + table->slots[k] - 1;
            return LITRYN_OK;
        }
    }
    if (table->lists.length >= SIZE_MAX - LITRYN_TAB_LIST_BUILT_IN ||
        s->count > SIZE_MAX - table->stops.length || bytes > SIZE_MAX - table->text.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Everything that can fail before anything is added. */
    litryn_result status = room(table, table->lists.length + 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&table->lists, table->lists.length + 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&table->stops, table->stops.length + s->count);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&table->text, table->text.length + bytes);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const list made = {.first = table->stops.length, .count = s->count, .hash = hash};
    for (size_t i = 0; i < s->count; ++i)
    {
        litryn_tab_stop t = s->stop[i];
        const size_t at = table->text.length;
        if (t.leader_length)
        {
            (void)litryn_vector_append(&table->text, s->text + t.leader, t.leader_length);
        }
        t.leader = t.leader_length ? at : 0;
        (void)litryn_vector_append(&table->stops, &t, 1);
    }
    (void)litryn_vector_append(&table->lists, &made, 1);
    table->slots[place(table->slots, table->slot_count, hash)] = table->lists.length;
    *handle = LITRYN_TAB_LIST_BUILT_IN + table->lists.length - 1;
    return LITRYN_OK;
}

size_t litryn_tab_table_bytes(const litryn_tab_table *t)
{
    return t ? t->lists.capacity * sizeof(list) + t->stops.capacity * sizeof(litryn_tab_stop) +
                   t->text.capacity + t->slot_count * sizeof(size_t)
             : 0;
}
