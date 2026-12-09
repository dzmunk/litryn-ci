#include "stop_table.h"

#include <stdint.h>
#include <string.h>

typedef struct list
{
    size_t first, count;
    uint64_t hash;
} list;

/* How one kind of list's elements hash and compare, field by field. */
typedef struct kind
{
    size_t size, align;
    uint64_t (*hash)(uint64_t hash, const void *element);
    bool (*same)(const void *a, const void *b);
} kind;

static uint64_t mix(uint64_t hash, uint64_t word)
{
    for (unsigned k = 0; k < 8; ++k)
    {
        hash = (hash ^ (word >> (8 * k) & 0xffu)) * UINT64_C(0x100000001b3);
    }
    return hash;
}

static uint64_t mix_rational(uint64_t hash, const litryn_quantity_rational *r)
{
    return mix(mix(mix(hash, r->numerator), r->denominator), r->negative);
}

static bool same_rational(const litryn_quantity_rational *a, const litryn_quantity_rational *b)
{
    return a->numerator == b->numerator && a->denominator == b->denominator &&
           a->negative == b->negative;
}

static uint64_t hash_length(uint64_t hash, const void *element)
{
    const litryn_quantity_length *l = element;
    return mix_rational(mix_rational(hash, &l->absolute), &l->em);
}

static bool same_length(const void *a, const void *b)
{
    const litryn_quantity_length *x = a, *y = b;
    return same_rational(&x->absolute, &y->absolute) && same_rational(&x->em, &y->em);
}

static const kind dash_kind = {sizeof(litryn_quantity_length), _Alignof(litryn_quantity_length),
                               hash_length, same_length};

static uint64_t hash_stop(uint64_t hash, const void *element)
{
    const litryn_gradient_stop *s = element;
    const litryn_ink *i = &s->ink;
    hash = mix_rational(mix(hash, s->rgb), &s->at);
    hash = mix(hash, (uint64_t)i->spot | (uint64_t)i->space << 32 | (uint64_t)i->flags << 40);
    return mix(hash, (uint64_t)i->value[0] | (uint64_t)i->value[1] << 16 |
                         (uint64_t)i->value[2] << 32 | (uint64_t)i->value[3] << 48);
}

static bool same_stop(const void *a, const void *b)
{
    const litryn_gradient_stop *x = a, *y = b;
    return x->rgb == y->rgb && same_rational(&x->at, &y->at) && litryn_ink_equal(&x->ink, &y->ink);
}

static const kind stop_kind = {sizeof(litryn_gradient_stop), _Alignof(litryn_gradient_stop),
                               hash_stop, same_stop};

static uint64_t hash_of(const kind *k, const void *elements, size_t count)
{
    uint64_t hash = mix(UINT64_C(0xcbf29ce484222325), count);
    for (size_t i = 0; i < count; ++i)
    {
        hash = k->hash(hash, (const unsigned char *)elements + i * k->size);
    }
    return hash;
}

static bool same_list(const kind *k, const void *a, const void *b, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (!k->same((const unsigned char *)a + i * k->size,
                     (const unsigned char *)b + i * k->size))
        {
            return false;
        }
    }
    return true;
}

static litryn_result lists_init(litryn_stop_lists *l, litryn_allocator allocator, const kind *k)
{
    litryn_result status = litryn_vector_init(&l->lists, allocator, sizeof(list), _Alignof(list));
    return status == LITRYN_OK ? litryn_vector_init(&l->elements, allocator, k->size, k->align)
                               : status;
}

static void lists_destroy(litryn_stop_lists *l, litryn_allocator allocator)
{
    litryn_vector_destroy(&l->lists);
    litryn_vector_destroy(&l->elements);
    if (l->slots)
    {
        litryn_deallocate(allocator, l->slots, l->slot_count * sizeof(size_t), _Alignof(size_t));
    }
    l->slots = NULL;
    l->slot_count = 0;
}

/* The free slot a hash reaches, probing past the others. */
static size_t place(const size_t *slots, size_t count, uint64_t hash)
{
    size_t k = (size_t)hash & (count - 1);
    while (slots[k])
    {
        k = (k + 1) & (count - 1);
    }
    return k;
}

/* Room in the slots for `wanted` lists, at most half full. */
static litryn_result room(litryn_stop_lists *l, litryn_allocator allocator, size_t wanted)
{
    if (!wanted || (l->slot_count && wanted <= l->slot_count / 2))
    {
        return LITRYN_OK;
    }
    size_t count = l->slot_count ? l->slot_count : 8;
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
        litryn_allocate(allocator, count * sizeof(size_t), _Alignof(size_t), (void **)&slots);
    if (status != LITRYN_OK)
    {
        return status;
    }
    memset(slots, 0, count * sizeof(size_t));
    const list *lists = l->lists.data;
    for (size_t i = 0; i < l->lists.length; ++i)
    {
        slots[place(slots, count, lists[i].hash)] = i + 1;
    }
    if (l->slots)
    {
        litryn_deallocate(allocator, l->slots, l->slot_count * sizeof(size_t), _Alignof(size_t));
    }
    l->slots = slots;
    l->slot_count = count;
    return LITRYN_OK;
}

/* Reserves `into`'s room for `from`'s lists, so the copy itself cannot fail. */
static litryn_result lists_reserve(litryn_stop_lists *into, litryn_allocator allocator,
                                   const litryn_stop_lists *from)
{
    litryn_result status = litryn_vector_reserve_exact(&into->lists, from->lists.length);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&into->elements, from->elements.length);
    }
    return status == LITRYN_OK ? room(into, allocator, from->lists.length) : status;
}

static void lists_copy(litryn_stop_lists *into, const litryn_stop_lists *from)
{
    (void)litryn_vector_append(&into->lists, from->lists.data, from->lists.length);
    (void)litryn_vector_append(&into->elements, from->elements.data, from->elements.length);
    if (into->slot_count)
    {
        memset(into->slots, 0, into->slot_count * sizeof(size_t));
        const list *lists = into->lists.data;
        for (size_t i = 0; i < into->lists.length; ++i)
        {
            into->slots[place(into->slots, into->slot_count, lists[i].hash)] = i + 1;
        }
    }
}

static bool lists_read(const litryn_stop_lists *l, const kind *k, size_t handle,
                       const void **elements, size_t *count)
{
    *elements = NULL;
    *count = 0;
    if (!handle)
    {
        return true;
    }
    if (handle - 1 >= l->lists.length)
    {
        return false;
    }
    const list *at = &((const list *)l->lists.data)[handle - 1];
    *elements = (const unsigned char *)l->elements.data + at->first * k->size;
    *count = at->count;
    return true;
}

static litryn_result lists_intern(litryn_stop_lists *l, litryn_allocator allocator, const kind *k,
                                  const void *elements, size_t count, size_t *handle)
{
    if (!count)
    {
        *handle = 0;
        return LITRYN_OK;
    }
    /* Its size before any element is read. */
    if (count > SIZE_MAX / k->size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const uint64_t hash = hash_of(k, elements, count);
    const list *lists = l->lists.data;
    for (size_t s = l->slot_count ? (size_t)hash & (l->slot_count - 1) : 0;
         l->slot_count && l->slots[s]; s = (s + 1) & (l->slot_count - 1))
    {
        const list *held = &lists[l->slots[s] - 1];
        if (held->hash == hash && held->count == count &&
            same_list(k, (const unsigned char *)l->elements.data + held->first * k->size, elements,
                      count))
        {
            *handle = l->slots[s];
            return LITRYN_OK;
        }
    }
    if (l->lists.length >= SIZE_MAX - 1 || count > SIZE_MAX - l->elements.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* Everything that can fail before anything is added. */
    litryn_result status = room(l, allocator, l->lists.length + 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&l->lists, l->lists.length + 1);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve(&l->elements, l->elements.length + count);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const list made = {.first = l->elements.length, .count = count, .hash = hash};
    (void)litryn_vector_append(&l->elements, elements, count);
    (void)litryn_vector_append(&l->lists, &made, 1);
    l->slots[place(l->slots, l->slot_count, hash)] = l->lists.length;
    *handle = l->lists.length;
    return LITRYN_OK;
}

static size_t lists_bytes(const litryn_stop_lists *l, const kind *k)
{
    return l->lists.capacity * sizeof(list) + l->elements.capacity * k->size +
           l->slot_count * sizeof(size_t);
}

litryn_result litryn_stop_table_init(litryn_stop_table *table, litryn_allocator allocator)
{
    if (!table || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *table = (litryn_stop_table){.allocator = allocator};
    const litryn_result status = lists_init(&table->dashes, allocator, &dash_kind);
    return status == LITRYN_OK ? lists_init(&table->stops, allocator, &stop_kind) : status;
}

void litryn_stop_table_destroy(litryn_stop_table *table)
{
    if (table)
    {
        lists_destroy(&table->dashes, table->allocator);
        lists_destroy(&table->stops, table->allocator);
    }
}

litryn_result litryn_stop_table_copy(litryn_stop_table *into, const litryn_stop_table *from)
{
    if (!into || !from || into->dashes.lists.length || into->stops.lists.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Every room before any list, so a failure leaves `into` empty. */
    litryn_result status = lists_reserve(&into->dashes, into->allocator, &from->dashes);
    status =
        status == LITRYN_OK ? lists_reserve(&into->stops, into->allocator, &from->stops) : status;
    if (status == LITRYN_OK)
    {
        lists_copy(&into->dashes, &from->dashes);
        lists_copy(&into->stops, &from->stops);
    }
    return status;
}

size_t litryn_stop_table_bytes(const litryn_stop_table *table)
{
    return table ? lists_bytes(&table->dashes, &dash_kind) + lists_bytes(&table->stops, &stop_kind)
                 : 0;
}

litryn_result litryn_stop_table_intern_dash(litryn_stop_table *table,
                                            const litryn_quantity_length *dash, size_t count,
                                            size_t *handle)
{
    if (!table || !handle || (count && !dash))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return lists_intern(&table->dashes, table->allocator, &dash_kind, dash, count, handle);
}

bool litryn_stop_table_dash(const litryn_stop_table *table, size_t handle,
                            const litryn_quantity_length **dash, size_t *count)
{
    const void *elements = NULL;
    *count = 0;
    const bool found =
        handle ? table && lists_read(&table->dashes, &dash_kind, handle, &elements, count) : true;
    *dash = elements;
    return found;
}

litryn_result litryn_stop_table_translate_dash(litryn_stop_table *into,
                                               const litryn_stop_table *from, size_t handle,
                                               size_t *out)
{
    const litryn_quantity_length *dash = NULL;
    size_t count = 0;
    if (!into || !out || !litryn_stop_table_dash(from, handle, &dash, &count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (into == from)
    {
        *out = handle;
        return LITRYN_OK;
    }
    return litryn_stop_table_intern_dash(into, dash, count, out);
}

litryn_result litryn_stop_table_intern_gradient(litryn_stop_table *table,
                                                const litryn_gradient_stop *stops, size_t count,
                                                size_t *handle)
{
    if (!table || !handle || (count && !stops))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return lists_intern(&table->stops, table->allocator, &stop_kind, stops, count, handle);
}

bool litryn_stop_table_gradient(const litryn_stop_table *table, size_t handle,
                                const litryn_gradient_stop **stops, size_t *count)
{
    const void *elements = NULL;
    *count = 0;
    const bool found =
        handle ? table && lists_read(&table->stops, &stop_kind, handle, &elements, count) : true;
    *stops = elements;
    return found;
}

litryn_result litryn_stop_table_translate_gradient(litryn_stop_table *into,
                                                   const litryn_stop_table *from, size_t handle,
                                                   size_t *out)
{
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    if (!into || !out || !litryn_stop_table_gradient(from, handle, &stops, &count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (into == from)
    {
        *out = handle;
        return LITRYN_OK;
    }
    return litryn_stop_table_intern_gradient(into, stops, count, out);
}

bool litryn_stop_table_gradient_equal(const litryn_stop_table *ta, const litryn_gradient *a,
                                      const litryn_stop_table *tb, const litryn_gradient *b)
{
    if (ta == tb)
    {
        return litryn_gradient_equal(a, b);
    }
    const litryn_gradient_stop *x = NULL, *y = NULL;
    size_t m = 0, n = 0;
    litryn_gradient same = *b;
    same.stops = a->stops;
    if (!litryn_gradient_equal(a, &same) || !litryn_stop_table_gradient(ta, a->stops, &x, &m) ||
        !litryn_stop_table_gradient(tb, b->stops, &y, &n) || m != n)
    {
        return false;
    }
    for (size_t i = 0; i < m; ++i)
    {
        if (!same_stop(&x[i], &y[i]))
        {
            return false;
        }
    }
    return true;
}
