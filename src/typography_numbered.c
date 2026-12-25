/* The records a typography store's contexts name by number (litryn_typography_record_kind): those
 * made between two cuts of the text in one block, held by reference, and those made since the
 * last. */
#include "typography_build.h"
#include <assert.h>
#include <stddef.h>
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

enum
{
    KINDS = LITRYN_TYPOGRAPHY_RECORD_KINDS,
    SUM_BYTES = KINDS
};

static const struct
{
    size_t size, alignment;
} shape[KINDS] = {
    [LITRYN_TYPOGRAPHY_TABLES] = {sizeof(litryn_table), _Alignof(litryn_table)},
    [LITRYN_TYPOGRAPHY_TABLE_PARTS] = {sizeof(litryn_table_part), _Alignof(litryn_table_part)},
    [LITRYN_TYPOGRAPHY_TABLE_WIDTHS] = {sizeof(litryn_table_width), _Alignof(litryn_table_width)},
    [LITRYN_TYPOGRAPHY_TABLE_CELLS] = {sizeof(litryn_table_cell), _Alignof(litryn_table_cell)},
    [LITRYN_TYPOGRAPHY_GRADIENTS] = {sizeof(litryn_gradient), _Alignof(litryn_gradient)}};

/* What was made between two cuts, immutable and counted: each kind's records together, `at` its
 * first's offset from the block. */
typedef struct record_block
{
    litryn_allocator allocator;
    size_t references, bytes;
    size_t count[KINDS], at[KINDS];
} record_block;

static litryn_block_metric entry_measure(const void *entry)
{
    const record_block *k = *(record_block *const *)entry;
    litryn_block_metric m = {.minimum = UINT64_MAX};
    memcpy(m.sum, k->count, sizeof(k->count));
    m.sum[SUM_BYTES] = k->bytes;
    return m;
}

static void entry_hold(void *entry)
{
    ++(*(record_block **)entry)->references;
}

static void entry_let_go(void *entry)
{
    record_block *k = *(record_block **)entry;
    if (!--k->references)
    {
        litryn_deallocate(k->allocator, k, k->bytes, _Alignof(max_align_t));
    }
}

litryn_result litryn_typography_numbered_init(litryn_typography_store *s)
{
    for (size_t k = 0; k < KINDS; ++k)
    {
        TRY(litryn_vector_init(&s->met[k], s->allocator, shape[k].size, shape[k].alignment));
    }
    return litryn_blocks_init_held(&s->numbered, s->allocator, sizeof(record_block *),
                                   entry_measure, entry_hold, entry_let_go);
}

/* What a store's one array of gradients takes. */
static size_t gradient_bytes(const litryn_typography_store *s)
{
    return s->gradients ? s->numbered.total[LITRYN_TYPOGRAPHY_GRADIENTS] * sizeof(litryn_gradient)
                        : 0;
}

void litryn_typography_numbered_destroy(litryn_typography_store *s)
{
    for (size_t k = 0; k < KINDS; ++k)
    {
        litryn_vector_destroy(&s->met[k]);
    }
    litryn_deallocate(s->allocator, s->gradients, gradient_bytes(s), _Alignof(litryn_gradient));
    s->gradients = NULL;
    litryn_blocks_destroy(&s->numbered);
}

size_t litryn_typography_numbered_bytes(const litryn_typography_store *s)
{
    size_t bytes = s->numbered.count * sizeof(record_block *) + s->numbered.total[SUM_BYTES] +
                   gradient_bytes(s);
    for (size_t k = 0; k < KINDS; ++k)
    {
        bytes += s->met[k].capacity * s->met[k].element_size;
    }
    return bytes;
}

size_t litryn_typography_record_count(const litryn_typography_store *s,
                                      litryn_typography_record_kind kind)
{
    return s->numbered.total[kind] + s->met[kind].length;
}

litryn_result litryn_typography_record_add(litryn_typography_store *s,
                                           litryn_typography_record_kind kind, const void *record)
{
    /* A context names a record by its number and one, in 32 bits. */
    return litryn_typography_record_count(s, kind) >= UINT32_MAX - 1
               ? LITRYN_ERROR_LIMIT
               : litryn_vector_append(&s->met[kind], record, 1);
}

const void *litryn_typography_record_at(const litryn_typography_store *s,
                                        litryn_typography_record_kind kind, size_t at)
{
    const size_t cut = s->numbered.total[kind];
    if (at >= cut)
    {
        return at - cut < s->met[kind].length
                   ? (const unsigned char *)s->met[kind].data + (at - cut) * shape[kind].size
                   : NULL;
    }
    litryn_blocks_place p;
    litryn_blocks_place_of(&s->numbered, kind, at, &p);
    const record_block *k = ((record_block *const *)p.run)[p.index - p.first];
    return (const unsigned char *)k + k->at[kind] + (at - p.prefix[kind]) * shape[kind].size;
}

void *litryn_typography_record_making(litryn_typography_store *s,
                                      litryn_typography_record_kind kind, size_t at)
{
    const size_t cut = s->numbered.total[kind];
    assert(at >= cut && at - cut < s->met[kind].length);
    return (unsigned char *)s->met[kind].data + (at - cut) * shape[kind].size;
}

litryn_result litryn_typography_numbered_cut(litryn_typography_store *s)
{
    record_block head = {.allocator = s->allocator, .references = 1, .bytes = sizeof(head)};
    bool any = false;
    for (size_t k = 0; k < KINDS; ++k)
    {
        const size_t count = s->met[k].length;
        const size_t mask = shape[k].alignment - 1;
        any |= count != 0;
        if (head.bytes > SIZE_MAX - mask)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        head.count[k] = count;
        head.at[k] = (head.bytes + mask) & ~mask;
        if (count > (SIZE_MAX - head.at[k]) / shape[k].size)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        head.bytes = head.at[k] + count * shape[k].size;
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    record_block *made = NULL;
    TRY(litryn_allocate(s->allocator, head.bytes, _Alignof(max_align_t), (void **)&made));
    *made = head;
    for (size_t k = 0; k < KINDS; ++k)
    {
        if (head.count[k])
        {
            memcpy((unsigned char *)made + head.at[k], s->met[k].data,
                   head.count[k] * shape[k].size);
        }
    }
    const litryn_result added = litryn_blocks_append(&s->numbered, &made);
    entry_let_go(&made); /* The sequence holds it. */
    for (size_t k = 0; added == LITRYN_OK && k < KINDS; ++k)
    {
        litryn_vector_clear(&s->met[k]);
    }
    return added;
}

/* The gradients of every block in one array, each block that has any found by its first. */
static litryn_result gather_gradients(litryn_typography_store *s)
{
    const size_t count = s->numbered.total[LITRYN_TYPOGRAPHY_GRADIENTS];
    if (!count || s->gradients)
    {
        return LITRYN_OK;
    }
    if (count > SIZE_MAX / sizeof(litryn_gradient))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_allocate(s->allocator, count * sizeof(litryn_gradient), _Alignof(litryn_gradient),
                        (void **)&s->gradients));
    for (size_t at = 0; at < count;)
    {
        litryn_blocks_place p;
        litryn_blocks_place_of(&s->numbered, LITRYN_TYPOGRAPHY_GRADIENTS, at, &p);
        const record_block *k = ((record_block *const *)p.run)[p.index - p.first];
        const size_t own = k->count[LITRYN_TYPOGRAPHY_GRADIENTS];
        memcpy(s->gradients + at, (const unsigned char *)k + k->at[LITRYN_TYPOGRAPHY_GRADIENTS],
               own * sizeof(litryn_gradient));
        at += own;
    }
    return LITRYN_OK;
}

litryn_result litryn_typography_numbered_finish(litryn_typography_store *s)
{
    TRY(gather_gradients(s));
    for (size_t k = 0; k < KINDS; ++k)
    {
        litryn_vector_destroy(&s->met[k]);
        TRY(litryn_vector_init(&s->met[k], s->allocator, shape[k].size, shape[k].alignment));
    }
    return litryn_blocks_finish(&s->numbered);
}

litryn_typography_numbered litryn_typography_store_numbered(const litryn_typography_store *s)
{
    litryn_typography_numbered n;
    for (size_t k = 0; k < KINDS; ++k)
    {
        n.count[k] = litryn_typography_record_count(s, (litryn_typography_record_kind)k);
    }
    return n;
}

/* The block the records after the first `n` begin with; *whole false where some of its own lie
 * among those. */
static size_t block_from(const litryn_typography_store *s, const litryn_typography_numbered *n,
                         bool *whole)
{
    size_t from = s->numbered.count;
    for (size_t k = 0; k < KINDS; ++k)
    {
        if (n->count[k] > s->numbered.total[k])
        {
            *whole = false;
            return from;
        }
        if (n->count[k] < s->numbered.total[k])
        {
            litryn_blocks_place p;
            litryn_blocks_place_of(&s->numbered, k, n->count[k], &p);
            from = p.index < from ? p.index : from;
        }
    }
    size_t before[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&s->numbered, from, before);
    *whole = *whole && !memcmp(before, n->count, sizeof(n->count));
    return from;
}

litryn_result litryn_typography_store_take(litryn_typography_store *s,
                                           const litryn_typography_store *last,
                                           const litryn_typography_numbered *start,
                                           const litryn_typography_numbered *end, bool *refused)
{
    bool whole = true;
    for (size_t k = 0; k < KINDS; ++k)
    {
        whole = whole && !s->met[k].length && s->numbered.total[k] == start->count[k] &&
                start->count[k] <= end->count[k];
    }
    const size_t first = whole ? block_from(last, start, &whole) : 0;
    const size_t past = whole ? block_from(last, end, &whole) : 0;
    *refused = !whole || !litryn_blocks_can_share(&s->numbered, &last->numbered);
    return *refused ? LITRYN_OK
                    : litryn_blocks_share(&s->numbered, &last->numbered, first, past - first);
}

bool litryn_typography_gradients_equal(const litryn_typography_store *a,
                                       const litryn_typography_store *b, size_t start, size_t end)
{
    for (size_t i = start; i < end; ++i)
    {
        const litryn_gradient *x = litryn_typography_record_at(a, LITRYN_TYPOGRAPHY_GRADIENTS, i);
        const litryn_gradient *y = litryn_typography_record_at(b, LITRYN_TYPOGRAPHY_GRADIENTS, i);
        if (!x || !y || !litryn_gradient_equal(x, y))
        {
            return false;
        }
    }
    return true;
}
