#include "chunk_driver.h"
#include "chunk_key_index.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(LITRYN_DRIVER_SPACES == LITRYN_BLOCK_METRICS,
               "a chunk's counts are its entry's measure");

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Order labels lie in (0, LABEL_END); a build made whole spaces its chunks' LABEL_SPACING apart. */
#define LABEL_END ((litryn_u64)1 << 62)
#define LABEL_SPACING ((litryn_u64)1 << 32)

/* Every record the driver lays out starts at an address aligned for any type. */
#define ALIGN _Alignof(max_align_t)

static size_t rounded(size_t size)
{
    return size > SIZE_MAX - (ALIGN - 1) ? SIZE_MAX : (size + ALIGN - 1) / ALIGN * ALIGN;
}

/* One allocation holding the further identities, reads and prefix values of chunks made
 * together: held by each chunk entry naming one of them, given back when the last goes. */
typedef struct batch
{
    litryn_allocator allocator;
    size_t references, bytes;
    const litryn_driver_records *records; /* How its chunks' records are held. */
} batch;

/* A chunk's further identities, reads, read values and the prefix value it hands on, laid out
 * after this header in that order, the prefix at `prefix_at` from its start; and its id and
 * record. */
typedef struct extra
{
    batch *owner;
    size_t bytes;
    size_t identity_count, read_count, value_length, prefix_at;
    litryn_u64 id;
    const void *record; /* Held by each entry naming this extra. */
} extra;

/* A chunk's entry in its sequence's persistent sequence: its counts, its own node's identity and
 * what else it holds (NULL for a chunk of one node, no reads and no prefix value). */
typedef struct entry
{
    size_t count[LITRYN_DRIVER_SPACES];
    litryn_u64 identity;
    litryn_u64 label; /* Its order label: labels increase with the chunks' positions. */
    litryn_u64 flags;
    const extra *extra;
} entry;

struct litryn_driver_sequence
{
    litryn_allocator allocator;
    size_t references, allocation, prefix_size, extra_bytes;
    litryn_blocks chunks;
    /* The index: identities' keys, reads' names (chunk_key_index.h); NULL for none. */
    const litryn_key_node *ids, *names;
    const unsigned char *prefix; /* Handed into the first chunk; NULL for zero prefix_size. */
    const litryn_driver_records *records;
    const litryn_u64 *gone; /* The last sequence's ids it holds no more (the report's `gone`). */
    size_t gone_count;
};

/* A made chunk waiting to be placed: its further identities, reads and prefix value in the
 * build's vectors; its record, held by the build, and the id of the chunk it stands for when
 * backdated. */
typedef struct pending
{
    size_t count[LITRYN_DRIVER_SPACES];
    litryn_u64 identity;
    size_t first_identity, identity_count, first_read, read_count;
    const void *record;
    litryn_u64 id, label, flags;
    bool backdated;
} pending;

static const unsigned char *extra_base(const extra *x)
{
    return (const unsigned char *)(const void *)x;
}

static const litryn_u64 *extra_identities(const extra *x)
{
    return (const litryn_u64 *)(const void *)(extra_base(x) + rounded(sizeof(extra)));
}

static const litryn_driver_read *extra_reads(const extra *x)
{
    return (const litryn_driver_read *)(const void *)(extra_identities(x) + x->identity_count);
}

static const unsigned char *extra_values(const extra *x)
{
    return (const unsigned char *)(const void *)(extra_reads(x) + x->read_count);
}

static litryn_block_metric measure(const void *at)
{
    const entry *e = at;
    litryn_block_metric m = {.minimum = e->label, .flags = e->flags};
    memcpy(m.sum, e->count, sizeof(m.sum));
    return m;
}

static void hold_entry(void *at)
{
    const entry *e = at;
    if (e->extra)
    {
        batch *b = e->extra->owner;
        ++b->references;
        if (e->extra->record)
        {
            b->records->hold(b->records->user, e->extra->record);
        }
    }
}

static void let_go_entry(void *at)
{
    const entry *e = at;
    if (e->extra)
    {
        batch *b = e->extra->owner;
        if (e->extra->record)
        {
            b->records->drop(b->records->user, e->extra->record);
        }
        if (--b->references == 0)
        {
            litryn_deallocate(b->allocator, b, b->bytes, ALIGN);
        }
    }
}

litryn_result litryn_driver_build_init(litryn_driver_build *b, litryn_allocator allocator,
                                       size_t prefix_size, const void *prefix)
{
    return litryn_driver_build_init_records(b, allocator, prefix_size, prefix, NULL, NULL);
}

litryn_result litryn_driver_build_init_records(litryn_driver_build *b, litryn_allocator allocator,
                                               size_t prefix_size, const void *prefix,
                                               const litryn_driver_records *records,
                                               litryn_record_ids *ids)
{
    if (!b || !litryn_allocator_is_valid(allocator) || (prefix_size && !prefix) ||
        (records && (!records->hold || !records->drop)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *b = (litryn_driver_build){
        .allocator = allocator, .prefix_size = prefix_size, .records = records, .ids = ids};
    litryn_result s = litryn_vector_init(&b->chunks, allocator, sizeof(pending), _Alignof(pending));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&b->identities, allocator, sizeof(litryn_u64), _Alignof(uint64_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&b->reads, allocator, sizeof(litryn_driver_read),
                               _Alignof(litryn_driver_read));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&b->values, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&b->prefixes, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&b->first, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_blocks_init_held(&b->placed, allocator, sizeof(entry), measure, hold_entry,
                                    let_go_entry);
    }
    if (s == LITRYN_OK && prefix_size)
    {
        s = litryn_vector_append(&b->first, prefix, prefix_size);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(b);
    }
    return s;
}

/* The build's holds of its waiting chunks' records given back. */
static void drop_waiting(litryn_driver_build *b)
{
    const pending *p = b->chunks.data;
    for (size_t i = 0; i < b->chunks.length; ++i)
    {
        if (p[i].record)
        {
            b->records->drop(b->records->user, p[i].record);
        }
    }
}

void litryn_driver_build_destroy(litryn_driver_build *b)
{
    if (!b)
    {
        return;
    }
    drop_waiting(b);
    litryn_vector_destroy(&b->chunks);
    litryn_vector_destroy(&b->identities);
    litryn_vector_destroy(&b->reads);
    litryn_vector_destroy(&b->values);
    litryn_vector_destroy(&b->prefixes);
    litryn_vector_destroy(&b->first);
    litryn_blocks_destroy(&b->placed);
}

/* The chunks added so far. */
static size_t build_count(const litryn_driver_build *b)
{
    return b ? b->placed.count + b->chunks.length : 0;
}

litryn_result litryn_driver_build_chunk(litryn_driver_build *b, litryn_u64 identity,
                                        const size_t count[LITRYN_DRIVER_SPACES],
                                        const void *prefix)
{
    if (!b || !count || (b->prefix_size && !prefix))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Labelled in order; a walk labels its made chunks again between their neighbours'. */
    const litryn_u64 at = (litryn_u64)build_count(b) + 1;
    if (at >= LABEL_END / LABEL_SPACING)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    pending c = {.identity = identity,
                 .first_identity = b->identities.length,
                 .first_read = b->reads.length,
                 .label = at * LABEL_SPACING};
    memcpy(c.count, count, sizeof(c.count));
    TRY(litryn_vector_reserve(&b->prefixes, b->prefixes.length + b->prefix_size));
    TRY(litryn_vector_append(&b->chunks, &c, 1));
    return b->prefix_size ? litryn_vector_append(&b->prefixes, prefix, b->prefix_size) : LITRYN_OK;
}

litryn_result litryn_driver_build_identity(litryn_driver_build *b, litryn_u64 identity)
{
    if (!b || !b->chunks.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(&b->identities, &identity, 1));
    ++((pending *)b->chunks.data)[b->chunks.length - 1].identity_count;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_read(litryn_driver_build *b, litryn_u64 name, litryn_u64 reader,
                                       const void *value, size_t length)
{
    if (!b || !b->chunks.length || (length && !value))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_driver_read r = {
        .name = name, .reader = reader, .value = b->values.length, .length = length};
    TRY(litryn_vector_reserve(&b->reads, b->reads.length + 1));
    TRY(litryn_vector_append(&b->values, value, length));
    TRY(litryn_vector_append(&b->reads, &r, 1));
    ++((pending *)b->chunks.data)[b->chunks.length - 1].read_count;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_flags(litryn_driver_build *b, litryn_u64 flags)
{
    if (!b || !b->chunks.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    ((pending *)b->chunks.data)[b->chunks.length - 1].flags = flags;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_id(litryn_driver_build *b, litryn_u64 id)
{
    if (!b || !b->chunks.length || !id)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    pending *p = (pending *)b->chunks.data + b->chunks.length - 1;
    if (p->id)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* One id a chunk. */
    }
    p->id = id;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_record(litryn_driver_build *b, const void *record)
{
    if (!b || !b->records || !b->chunks.length || !record)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    pending *p = (pending *)b->chunks.data + b->chunks.length - 1;
    if (p->record)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* One record a chunk. */
    }
    b->records->hold(b->records->user, record);
    p->record = record;
    return LITRYN_OK;
}

/* The bytes a waiting chunk's extra takes, zero when it needs none; SIZE_MAX past the address
 * space. */
static size_t extra_size(const litryn_driver_build *b, const pending *p)
{
    if (!p->identity_count && !p->read_count && !b->prefix_size && !p->record && !p->id)
    {
        return 0;
    }
    size_t values = 0;
    for (size_t r = 0; r < p->read_count; ++r)
    {
        /* Bounded by the values vector's length. */
        values += ((const litryn_driver_read *)b->reads.data)[p->first_read + r].length;
    }
    if (p->identity_count > SIZE_MAX / 2 / sizeof(litryn_u64) ||
        p->read_count > SIZE_MAX / 2 / sizeof(litryn_driver_read) || values > SIZE_MAX / 4 ||
        b->prefix_size > SIZE_MAX / 4)
    {
        return SIZE_MAX;
    }
    const size_t fixed = rounded(sizeof(extra)) + p->identity_count * sizeof(litryn_u64) +
                         p->read_count * sizeof(litryn_driver_read);
    if (fixed > SIZE_MAX / 2)
    {
        return SIZE_MAX;
    }
    return rounded(rounded(fixed + values) + b->prefix_size);
}

/* The waiting chunks placed, in order, their extras in one batch. */
static litryn_result flush(litryn_driver_build *b)
{
    const size_t n = b->chunks.length;
    if (!n)
    {
        return LITRYN_OK;
    }
    pending *p = b->chunks.data;
    /* A new chunk's id, drawn before anything is placed; one that fails later is never given. */
    for (size_t i = 0; b->ids && i < n; ++i)
    {
        if (!p[i].backdated && !p[i].id)
        {
            TRY(litryn_record_id_take(b->ids, &p[i].id));
        }
    }
    size_t total = rounded(sizeof(batch));
    size_t extras = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const size_t size = extra_size(b, &p[i]);
        if (size > SIZE_MAX / 2 - total)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        total += size;
        extras += size;
    }
    batch *owner = NULL;
    if (extras)
    {
        TRY(litryn_allocate(b->allocator, total, ALIGN, (void **)&owner));
        /* The flush's own hold, given back below: a batch no entry took goes with it. */
        *owner = (batch){
            .allocator = b->allocator, .references = 1, .bytes = total, .records = b->records};
    }
    unsigned char *at = owner ? (unsigned char *)(void *)owner + rounded(sizeof(batch)) : NULL;
    const litryn_u64 *identities = b->identities.data;
    const litryn_driver_read *reads = b->reads.data;
    const unsigned char *values = b->values.data;
    const unsigned char *prefixes = b->prefixes.data;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < n; ++i)
    {
        entry e = {.identity = p[i].identity, .label = p[i].label, .flags = p[i].flags};
        memcpy(e.count, p[i].count, sizeof(e.count));
        const size_t size = extra_size(b, &p[i]);
        if (size)
        {
            if (!at)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            extra *x = (extra *)(void *)at;
            *x = (extra){.owner = owner,
                         .bytes = size,
                         .identity_count = p[i].identity_count,
                         .read_count = p[i].read_count,
                         .id = p[i].id,
                         .record = p[i].record};
            litryn_u64 *ids = (litryn_u64 *)(void *)(at + rounded(sizeof(extra)));
            if (p[i].identity_count)
            {
                memcpy(ids, identities + p[i].first_identity, p[i].identity_count * sizeof(*ids));
            }
            litryn_driver_read *r = (litryn_driver_read *)(void *)(ids + p[i].identity_count);
            unsigned char *v = (unsigned char *)(void *)(r + p[i].read_count);
            size_t value = 0;
            for (size_t k = 0; k < p[i].read_count; ++k)
            {
                const litryn_driver_read *from = &reads[p[i].first_read + k];
                r[k] = (litryn_driver_read){.name = from->name,
                                            .reader = from->reader,
                                            .value = value,
                                            .length = from->length};
                if (from->length)
                {
                    memcpy(v + value, values + from->value, from->length);
                }
                value += from->length;
            }
            x->value_length = value;
            x->prefix_at = rounded((size_t)(v + value - at));
            if (b->prefix_size)
            {
                memcpy(at + x->prefix_at, prefixes + i * b->prefix_size, b->prefix_size);
            }
            e.extra = x;
            at += size;
        }
        s = litryn_blocks_append(&b->placed, &e);
        if (s == LITRYN_OK)
        {
            b->extra_bytes += size;
        }
    }
    if (owner && --owner->references == 0)
    {
        litryn_deallocate(b->allocator, owner, total, ALIGN);
    }
    /* The placed entries hold the records now; those not placed go with the build's holds. */
    drop_waiting(b);
    litryn_vector_clear(&b->chunks);
    litryn_vector_clear(&b->identities);
    litryn_vector_clear(&b->reads);
    litryn_vector_clear(&b->values);
    litryn_vector_clear(&b->prefixes);
    return s;
}

/* A chunk's keys, each with `label`, as ops on the index: its identities on `ids`, its reads'
 * names on `names`. */
static litryn_result chunk_ops(const entry *e, litryn_u64 label, bool insert, litryn_vector *ids,
                               litryn_vector *names)
{
    const litryn_key_op own = {.pair = {.key = e->identity, .label = label}, .insert = insert};
    TRY(litryn_vector_append(ids, &own, 1));
    const extra *x = e->extra;
    for (size_t f = 0; x && f < x->identity_count; ++f)
    {
        const litryn_key_op o = {.pair = {.key = extra_identities(x)[f], .label = label},
                                 .insert = insert};
        TRY(litryn_vector_append(ids, &o, 1));
    }
    for (size_t f = 0; x && f < x->read_count; ++f)
    {
        const litryn_key_op o = {.pair = {.key = extra_reads(x)[f].name, .label = label},
                                 .insert = insert};
        TRY(litryn_vector_append(names, &o, 1));
    }
    return LITRYN_OK;
}

/* Ops in the index's order, each once: a chunk naming a key twice holds it once. */
static void sort_ops(litryn_vector *ops)
{
    litryn_key_op *o = ops->data;
    if (ops->length > 1)
    {
        qsort(o, ops->length, sizeof(*o), litryn_key_op_order);
    }
    size_t kept = 0;
    for (size_t i = 0; i < ops->length; ++i)
    {
        if (!kept || litryn_key_op_order(&o[kept - 1], &o[i]))
        {
            o[kept++] = o[i];
        }
    }
    ops->length = kept;
}

/* The flat index of the chunks, as insertions in order: every key of each with its label. Refused
 * unless the labels increase with the chunks, each in (0, LABEL_END). */
static litryn_result flat_keys(const litryn_blocks *chunks, litryn_vector *ids,
                               litryn_vector *names)
{
    litryn_blocks_cursor c;
    TRY(litryn_blocks_cursor_begin(chunks, 0, &c));
    litryn_u64 last = 0;
    for (const entry *e = litryn_blocks_cursor_get(&c); e;
         e = litryn_blocks_cursor_next(&c) ? litryn_blocks_cursor_get(&c) : NULL)
    {
        if (e->label <= last || e->label >= LABEL_END)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = e->label;
        TRY(chunk_ops(e, e->label, true, ids, names));
    }
    sort_ops(ids);
    sort_ops(names);
    return LITRYN_OK;
}

static litryn_u64 label_of(const litryn_blocks *chunks, size_t chunk)
{
    return ((const entry *)litryn_blocks_get(chunks, chunk))->label;
}

/* The first chunk whose label is `label` or more; the count of chunks for none. */
static size_t label_at_least(const litryn_blocks *chunks, litryn_u64 label)
{
    const size_t before =
        label ? litryn_blocks_find_previous_minimum(chunks, chunks->count, label) : SIZE_MAX;
    return before == SIZE_MAX ? 0 : before + 1;
}

/* The chunk of the sequence labelled `label`, which its index names: found by the labels' fold in
 * time logarithmic in the chunks. */
static size_t labelled(const litryn_driver_sequence *s, litryn_u64 label)
{
    return litryn_blocks_find_previous_minimum(&s->chunks, s->chunks.count, label + 1);
}

/* Order maintenance (Bender, Cole, Demaine, Farach-Colton and Zito, "Two simplified algorithms
 * for maintaining order in a list", 2002). Made chunks that found no label free between their
 * neighbours' hold their left neighbour's label (0 when first): chunk `at` is the first. The
 * smallest aligned range of 2^i labels about that label holding at most (4/3)^i chunks, they
 * included (density at most T^-i with T = 3/2), is labelled again evenly; the whole universe
 * when none does. Each chunk made is so charged at most 2 / (T - 1) = 4 relabellings at each of
 * the 62 levels, at most 248 amortized, while the chunks number at most (4/3)^62 (about 5.5e7).
 * Chunks made at one place again and again (Enter held) relabel on about one walk in ten, about
 * seven chunks for each made: a gap shrinks by a third at most per walk. *out: `chunks` with the
 * range's chunks as new entries, every other shared; the old entries stay as they are for the
 * sequences holding them. The range in [*first, *end). */
static litryn_result relabel(const litryn_blocks *chunks, size_t at, litryn_blocks *out,
                             size_t *first, size_t *end)
{
    const litryn_u64 x = label_of(chunks, at);
    litryn_u64 base = 0;
    litryn_u64 width = LABEL_END;
    *first = 0;
    *end = chunks->count;
    litryn_u64 limit = (litryn_u64)1 << 16; /* (4/3)^i, with 16 bits of fraction. */
    for (unsigned i = 1; i < 62; ++i)
    {
        limit = limit * 4 / 3;
        const litryn_u64 w = (litryn_u64)1 << i;
        const litryn_u64 low = x & ~(w - 1);
        const size_t f = label_at_least(chunks, low);
        const size_t t = label_at_least(chunks, low + w);
        if ((litryn_u64)(t - f) <= limit >> 16 && (litryn_u64)(t - f) < w)
        {
            base = low;
            width = w;
            *first = f;
            *end = t;
            break;
        }
    }
    const size_t n = *end - *first;
    const litryn_u64 step = width / ((litryn_u64)n + 1);
    TRY(litryn_blocks_init_held(out, chunks->allocator, sizeof(entry), measure, hold_entry,
                                let_go_entry));
    litryn_result s = *first ? litryn_blocks_share(out, chunks, 0, *first) : LITRYN_OK;
    litryn_blocks_cursor c;
    s = s == LITRYN_OK && n ? litryn_blocks_cursor_begin(chunks, *first, &c) : s;
    for (size_t j = 0; s == LITRYN_OK && j < n; ++j)
    {
        entry e = *(const entry *)litryn_blocks_cursor_get(&c);
        e.label = base + (j + 1) * step;
        s = litryn_blocks_append(out, &e);
        (void)litryn_blocks_cursor_next(&c);
    }
    s = s == LITRYN_OK && *end < chunks->count
            ? litryn_blocks_share(out, chunks, *end, chunks->count - *end)
            : s;
    s = s == LITRYN_OK ? litryn_blocks_finish(out) : s;
    if (s != LITRYN_OK)
    {
        litryn_blocks_destroy(out);
    }
    return s;
}

/* Last chunks [at, end) replaced by the new sequence's [made_at, made_at + made), made from or
 * reading other keys than they did, or more or fewer. */
typedef struct splice
{
    size_t at, end, made_at, made;
} splice;

/* How a walk's index is made: the last one's held again (`shared`); or the last one's with the
 * splices' keys and the relabelled chunks' moved; or, with no `last`, made from the chunks.
 * `crowded`: the first chunks of made runs given no free label (relabel), ascending. `gone`: the
 * last sequence's ids the new one holds no more. `relabelled`: the chunks labelled again. */
typedef struct index_from
{
    const litryn_driver_sequence *last;
    bool shared;
    const splice *splices;
    size_t count;
    const size_t *crowded;
    size_t crowded_count;
    litryn_allocator scratch;
    const litryn_u64 *gone;
    size_t gone_count;
    size_t relabelled;
} index_from;

static int by_first(const void *a, const void *b)
{
    const size_t *x = a;
    const size_t *y = b;
    return (x[0] > y[0]) - (x[0] < y[0]);
}

/* The relabelled chunks [first, end) of `chunks`, but for the splices' made ones, moved in the
 * index: their keys with the labels `was` gave them out, with their new ones in. */
static litryn_result moved_chunks(const index_from *from, const litryn_blocks *was,
                                  const litryn_blocks *chunks, size_t first, size_t end,
                                  litryn_vector *ids, litryn_vector *names)
{
    size_t p = 0;
    for (size_t j = first; j < end; ++j)
    {
        while (p < from->count && from->splices[p].made_at + from->splices[p].made <= j)
        {
            ++p;
        }
        if (p < from->count && from->splices[p].made_at <= j)
        {
            continue; /* Made: its keys go in with the splice's. */
        }
        const entry *old = litryn_blocks_get(was, j);
        const entry *now = litryn_blocks_get(chunks, j);
        TRY(chunk_ops(old, old->label, false, ids, names));
        TRY(chunk_ops(now, now->label, true, ids, names));
    }
    return LITRYN_OK;
}

/* The ops moving the last index to the build's chunks: the crowded runs given labels first. */
static litryn_result moved_ops(litryn_driver_build *b, index_from *from, litryn_vector *ids,
                               litryn_vector *names)
{
    litryn_vector ranges;
    TRY(litryn_vector_init(&ranges, from->scratch, 2 * sizeof(size_t), _Alignof(size_t)));
    litryn_blocks was = b->placed;
    bool moved = false;
    litryn_result s = LITRYN_OK;
    for (size_t k = 0; s == LITRYN_OK && k < from->crowded_count; ++k)
    {
        const size_t at = from->crowded[k];
        if (label_of(&b->placed, at) > (at ? label_of(&b->placed, at - 1) : 0))
        {
            continue; /* Given room by a range relabelled before. */
        }
        litryn_blocks now;
        size_t range[2];
        s = relabel(&b->placed, at, &now, &range[0], &range[1]);
        if (s == LITRYN_OK)
        {
            if (moved)
            {
                litryn_blocks_destroy(&b->placed);
            }
            b->placed = now;
            moved = true;
            s = litryn_vector_append(&ranges, range, 1);
        }
    }
    for (size_t p = 0; s == LITRYN_OK && p < from->count; ++p)
    {
        const splice *sp = &from->splices[p];
        for (size_t j = sp->at; s == LITRYN_OK && j < sp->end; ++j)
        {
            const entry *e = litryn_blocks_get(&from->last->chunks, j);
            s = chunk_ops(e, e->label, false, ids, names);
        }
        for (size_t j = sp->made_at; s == LITRYN_OK && j < sp->made_at + sp->made; ++j)
        {
            const entry *e = litryn_blocks_get(&b->placed, j);
            s = chunk_ops(e, e->label, true, ids, names);
        }
    }
    /* The ranges relabelled, each chunk once. */
    size_t *r = ranges.data;
    if (s == LITRYN_OK && ranges.length > 1)
    {
        qsort(r, ranges.length, 2 * sizeof(size_t), by_first);
    }
    size_t done = 0;
    for (size_t k = 0; s == LITRYN_OK && k < ranges.length; ++k)
    {
        const size_t first = r[2 * k] > done ? r[2 * k] : done;
        if (first < r[2 * k + 1])
        {
            s = moved_chunks(from, &was, &b->placed, first, r[2 * k + 1], ids, names);
            from->relabelled += r[2 * k + 1] - first;
            done = r[2 * k + 1];
        }
    }
    if (moved)
    {
        litryn_blocks_destroy(&was);
    }
    litryn_vector_destroy(&ranges);
    if (s == LITRYN_OK)
    {
        sort_ops(ids);
        sort_ops(names);
    }
    return s;
}

/* The build's index, as `from` says (NULL: made from its chunks). */
static litryn_result make_index(litryn_driver_build *b, index_from *from,
                                const litryn_key_node **ids, const litryn_key_node **names)
{
    *ids = NULL;
    *names = NULL;
    if (from && from->shared)
    {
        litryn_key_tree_hold(*ids = from->last->ids);
        litryn_key_tree_hold(*names = from->last->names);
        return LITRYN_OK;
    }
    const litryn_allocator scratch = from ? from->scratch : b->allocator;
    litryn_vector id_ops;
    litryn_vector name_ops;
    TRY(litryn_vector_init(&id_ops, scratch, sizeof(litryn_key_op), _Alignof(litryn_key_op)));
    TRY(litryn_vector_init(&name_ops, scratch, sizeof(litryn_key_op), _Alignof(litryn_key_op)));
    litryn_result s =
        from ? moved_ops(b, from, &id_ops, &name_ops) : flat_keys(&b->placed, &id_ops, &name_ops);
    const litryn_key_node *last_ids = from ? from->last->ids : NULL;
    const litryn_key_node *last_names = from ? from->last->names : NULL;
    s = s == LITRYN_OK ? litryn_key_tree_apply(b->allocator, scratch, last_ids, id_ops.data,
                                               id_ops.length, ids)
                       : s;
    s = s == LITRYN_OK ? litryn_key_tree_apply(b->allocator, scratch, last_names, name_ops.data,
                                               name_ops.length, names)
                       : s;
    if (s != LITRYN_OK)
    {
        litryn_key_tree_drop(b->allocator, *ids);
        *ids = NULL;
    }
    litryn_vector_destroy(&id_ops);
    litryn_vector_destroy(&name_ops);
    return s;
}

/* The build committed, its index as `from` says. */
static litryn_result commit(litryn_driver_build *b, index_from *from, litryn_driver_sequence **out)
{
    litryn_result s = flush(b);
    s = s == LITRYN_OK ? litryn_blocks_finish(&b->placed) : s;
    const litryn_key_node *id_tree = NULL;
    const litryn_key_node *name_tree = NULL;
    s = s == LITRYN_OK ? make_index(b, from, &id_tree, &name_tree) : s;
    const size_t gone = from ? from->gone_count : 0;
    if (s == LITRYN_OK && gone > (SIZE_MAX / 4 - b->prefix_size) / sizeof(litryn_u64))
    {
        s = LITRYN_ERROR_OVERFLOW;
    }
    const size_t allocation = rounded(rounded(sizeof(litryn_driver_sequence)) + b->prefix_size) +
                              gone * sizeof(litryn_u64);
    litryn_driver_sequence *q = NULL;
    s = s == LITRYN_OK ? litryn_allocate(b->allocator, allocation, ALIGN, (void **)&q) : s;
    if (s != LITRYN_OK)
    {
        litryn_key_tree_drop(b->allocator, id_tree);
        litryn_key_tree_drop(b->allocator, name_tree);
        litryn_driver_build_destroy(b);
        return s;
    }
    unsigned char *prefix = (unsigned char *)(void *)q + rounded(sizeof(litryn_driver_sequence));
    if (b->prefix_size)
    {
        memcpy(prefix, b->first.data, b->prefix_size);
    }
    litryn_u64 *ids =
        (litryn_u64 *)(void *)((unsigned char *)(void *)q +
                               rounded(rounded(sizeof(litryn_driver_sequence)) + b->prefix_size));
    if (gone)
    {
        memcpy(ids, from->gone, gone * sizeof(*ids));
    }
    *q = (litryn_driver_sequence){.allocator = b->allocator,
                                  .references = 1,
                                  .allocation = allocation,
                                  .prefix_size = b->prefix_size,
                                  .extra_bytes = b->extra_bytes,
                                  .chunks = b->placed,
                                  .ids = id_tree,
                                  .names = name_tree,
                                  .prefix = b->prefix_size ? prefix : NULL,
                                  .records = b->records,
                                  .gone = gone ? ids : NULL,
                                  .gone_count = gone};
    /* The chunks are the sequence's now. */
    b->placed = (litryn_blocks){0};
    litryn_driver_build_destroy(b);
    *out = q;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_commit(litryn_driver_build *b, litryn_driver_sequence **out)
{
    if (!b || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return commit(b, NULL, out);
}

void litryn_driver_sequence_hold(const litryn_driver_sequence *s)
{
    if (s)
    {
        ++((litryn_driver_sequence *)(void *)s)->references;
    }
}

void litryn_driver_sequence_drop(const litryn_driver_sequence *s)
{
    litryn_driver_sequence *q = (litryn_driver_sequence *)(void *)s;
    if (q && --q->references == 0)
    {
        litryn_blocks_destroy(&q->chunks);
        litryn_key_tree_drop(q->allocator, q->ids);
        litryn_key_tree_drop(q->allocator, q->names);
        litryn_deallocate(q->allocator, q, q->allocation, ALIGN);
    }
}

const void *litryn_driver_sequence_prefix(const litryn_driver_sequence *s)
{
    return s ? s->prefix : NULL;
}

size_t litryn_driver_sequence_count(const litryn_driver_sequence *s)
{
    return s ? s->chunks.count : 0;
}

litryn_u64 litryn_driver_sequence_flags(const litryn_driver_sequence *s)
{
    return s ? s->chunks.flags : 0;
}

size_t litryn_driver_sequence_find_flagged(const litryn_driver_sequence *s, size_t from,
                                           litryn_u64 mask)
{
    if (!s || from >= s->chunks.count || !(s->chunks.flags & mask))
    {
        return s ? s->chunks.count : 0;
    }
    const size_t at = litryn_blocks_find_flagged(&s->chunks, from, mask);
    return at == SIZE_MAX ? s->chunks.count : at;
}

void litryn_driver_sequence_totals(const litryn_driver_sequence *s,
                                   size_t totals[LITRYN_DRIVER_SPACES])
{
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        totals[k] = s ? s->chunks.total[k] : 0;
    }
}

/* An entry as a chunk, its bases given. */
static void chunk_of(const litryn_driver_sequence *s, const entry *e, size_t index,
                     litryn_driver_chunk *out)
{
    const extra *x = e->extra;
    *out =
        (litryn_driver_chunk){.index = index,
                              .identity = e->identity,
                              .identities = x ? extra_identities(x) : NULL,
                              .identity_count = 1 + (x ? x->identity_count : 0),
                              .reads = x ? extra_reads(x) : NULL,
                              .read_count = x ? x->read_count : 0,
                              .values = x ? extra_values(x) : NULL,
                              .prefix = x && s->prefix_size ? extra_base(x) + x->prefix_at : NULL,
                              .id = x ? x->id : 0,
                              .record = x ? x->record : NULL,
                              .flags = e->flags};
    memcpy(out->count, e->count, sizeof(out->count));
}

litryn_result litryn_driver_sequence_chunk(const litryn_driver_sequence *s, size_t index,
                                           litryn_driver_chunk *out)
{
    if (!s || !out || index >= s->chunks.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    chunk_of(s, litryn_blocks_get(&s->chunks, index), index, out);
    litryn_blocks_prefix(&s->chunks, index, out->base);
    return LITRYN_OK;
}

size_t litryn_driver_sequence_find(const litryn_driver_sequence *s, size_t space, size_t unit)
{
    if (!s || space >= LITRYN_DRIVER_SPACES || unit >= s->chunks.total[space])
    {
        return s ? s->chunks.count : 0;
    }
    return litryn_blocks_find(&s->chunks, space, unit);
}

size_t litryn_driver_sequence_bytes(const litryn_driver_sequence *s)
{
    if (!s)
    {
        return 0;
    }
    /* Each chunk's entry, with its share of a block's room, and its extra. */
    const size_t entries = s->chunks.count * sizeof(entry);
    return s->allocation + entries + entries / 8 + s->extra_bytes + litryn_key_tree_bytes(s->ids) +
           litryn_key_tree_bytes(s->names);
}

const void *litryn_driver_record_at(const litryn_driver_sequence *s, litryn_driver_reader *reader,
                                    size_t i)
{
    if (!reader || !s)
    {
        return NULL;
    }
    const size_t stride = s->chunks.entry_size;
    if (reader->sequence != s || i < reader->first || i >= reader->end)
    {
        litryn_blocks_cursor c;
        if (litryn_blocks_cursor_begin(&s->chunks, i, &c) != LITRYN_OK)
        {
            return NULL;
        }
        size_t count;
        const unsigned char *at = litryn_blocks_cursor_span(&c, &count);
        if (!at)
        {
            return NULL;
        }
        /* The span starts at the cursor. Its offset is the number of
         * earlier entries in the same contiguous view. */
        *reader = (litryn_driver_reader){s, at - c.offset * stride, i - c.offset, i + count};
    }
    const entry *e = (const entry *)(const void *)(reader->entries + (i - reader->first) * stride);
    return e->extra ? e->extra->record : NULL;
}

litryn_result litryn_driver_cursor_begin(const litryn_driver_sequence *s, size_t index,
                                         litryn_driver_cursor *c)
{
    if (!s || !c || index > s->chunks.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *c = (litryn_driver_cursor){.sequence = s, .index = index};
    TRY(litryn_blocks_cursor_begin(&s->chunks, index, &c->at));
    litryn_blocks_prefix(&s->chunks, index, c->base);
    return LITRYN_OK;
}

bool litryn_driver_cursor_chunk(const litryn_driver_cursor *c, litryn_driver_chunk *out)
{
    const entry *e = c ? litryn_blocks_cursor_get(&c->at) : NULL;
    if (!e || !out)
    {
        return false;
    }
    chunk_of(c->sequence, e, c->index, out);
    memcpy(out->base, c->base, sizeof(out->base));
    return true;
}

void litryn_driver_cursor_next(litryn_driver_cursor *c)
{
    const entry *e = c ? litryn_blocks_cursor_get(&c->at) : NULL;
    if (!e)
    {
        return;
    }
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        c->base[k] += e->count[k];
    }
    ++c->index;
    (void)litryn_blocks_cursor_next(&c->at);
}

const void *litryn_driver_cursor_record(const litryn_driver_cursor *c)
{
    const entry *e = c ? litryn_blocks_cursor_get(&c->at) : NULL;
    return e && e->extra ? e->extra->record : NULL;
}

size_t litryn_driver_cursor_records(litryn_driver_cursor *c, const void **out, size_t n)
{
    size_t done = 0;
    while (c && done < n)
    {
        size_t k = 0;
        const unsigned char *at = litryn_blocks_cursor_span(&c->at, &k);
        if (!at)
        {
            break;
        }
        k = k < n - done ? k : n - done;
        const size_t stride = c->sequence->chunks.entry_size;
        for (size_t i = 0; i < k; ++i)
        {
            const entry *e = (const entry *)(const void *)(at + i * stride);
            out[done + i] = e->extra ? e->extra->record : NULL;
            for (size_t s = 0; s < LITRYN_DRIVER_SPACES; ++s)
            {
                c->base[s] += e->count[s];
            }
        }
        done += k;
        c->index += k;
        (void)litryn_blocks_cursor_skip(&c->at, k);
    }
    return done;
}

/* Whether two chunks are of the same identities, counts and reads, and hand on the same prefix
 * value (`prefix_size` bytes). */
static bool same_chunk(const litryn_driver_chunk *x, const litryn_driver_chunk *y,
                       size_t prefix_size)
{
    if (x->identity != y->identity || x->identity_count != y->identity_count ||
        (x->identity_count > 1 &&
         memcmp(x->identities, y->identities, (x->identity_count - 1) * sizeof(litryn_u64))) ||
        x->read_count != y->read_count || memcmp(x->count, y->count, sizeof(x->count)) ||
        x->flags != y->flags || (prefix_size && memcmp(x->prefix, y->prefix, prefix_size)))
    {
        return false;
    }
    for (size_t r = 0; r < x->read_count; ++r)
    {
        const litryn_driver_read *p = &x->reads[r];
        const litryn_driver_read *q = &y->reads[r];
        if (p->name != q->name || p->reader != q->reader || p->length != q->length ||
            (p->length && memcmp(x->values + p->value, y->values + q->value, p->length)))
        {
            return false;
        }
    }
    return true;
}

bool litryn_driver_sequence_equal(const litryn_driver_sequence *a, const litryn_driver_sequence *b)
{
    if (!a || !b)
    {
        return a == b;
    }
    if (a->chunks.count != b->chunks.count || a->prefix_size != b->prefix_size ||
        (a->prefix_size && memcmp(a->prefix, b->prefix, a->prefix_size)))
    {
        return false;
    }
    litryn_driver_cursor x;
    litryn_driver_cursor y;
    if (litryn_driver_cursor_begin(a, 0, &x) != LITRYN_OK ||
        litryn_driver_cursor_begin(b, 0, &y) != LITRYN_OK)
    {
        return false;
    }
    litryn_driver_chunk p;
    litryn_driver_chunk q;
    while (litryn_driver_cursor_chunk(&x, &p))
    {
        if (!litryn_driver_cursor_chunk(&y, &q) || !same_chunk(&p, &q, a->prefix_size))
        {
            return false;
        }
        litryn_driver_cursor_next(&x);
        litryn_driver_cursor_next(&y);
    }
    return !litryn_driver_cursor_chunk(&y, &q);
}

/* Whether a tree holds just the pairs of the insertions `ops`, in their order. */
static litryn_result same_pairs(const litryn_key_node *tree, const litryn_vector *ops)
{
    size_t count = 0;
    TRY(litryn_key_tree_check(tree, &count));
    if (count != ops->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_key_op *o = ops->data;
    litryn_key_cursor c;
    litryn_key_cursor_seek(tree, (litryn_key_pair){0}, &c);
    for (size_t i = 0; i < count; ++i, litryn_key_cursor_next(&c))
    {
        const litryn_key_pair *p = litryn_key_cursor_get(&c);
        if (!p || p->key != o[i].pair.key || p->label != o[i].pair.label)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_driver_sequence_check(const litryn_driver_sequence *s)
{
    if (!s)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector ids;
    litryn_vector names;
    TRY(litryn_vector_init(&ids, s->allocator, sizeof(litryn_key_op), _Alignof(litryn_key_op)));
    TRY(litryn_vector_init(&names, s->allocator, sizeof(litryn_key_op), _Alignof(litryn_key_op)));
    litryn_result r = flat_keys(&s->chunks, &ids, &names);
    r = r == LITRYN_OK ? same_pairs(s->ids, &ids) : r;
    r = r == LITRYN_OK ? same_pairs(s->names, &names) : r;
    litryn_vector_destroy(&ids);
    litryn_vector_destroy(&names);
    return r;
}

litryn_result litryn_driver_build_reads(litryn_driver_build *b, const litryn_driver_sequence *last,
                                        size_t chunk)
{
    litryn_driver_chunk c;
    if (!b || !last || !b->chunks.length ||
        litryn_driver_sequence_chunk(last, chunk, &c) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 1; i < c.identity_count; ++i)
    {
        TRY(litryn_driver_build_identity(b, c.identities[i - 1]));
    }
    for (size_t r = 0; r < c.read_count; ++r)
    {
        TRY(litryn_driver_build_read(b, c.reads[r].name, c.reads[r].reader,
                                     c.values + c.reads[r].value, c.reads[r].length));
    }
    return LITRYN_OK;
}

/* A chunk the walk makes again, and why. */
typedef struct dirty
{
    size_t chunk;
    unsigned why;
} dirty;

/* A candidate a made chunk may stand for: a replaced chunk's shape and index. */
typedef struct candidate
{
    litryn_u64 shape;
    size_t chunk;
    bool stood; /* A made chunk stands for it. */
} candidate;

/* The walk's state: the build, the sums handed on so far and the prefix value, whether every chunk
 * made equals the one it replaced and is made from and reads what it did, the runs made from or
 * reading other keys (splice, ascending), and the bytes of the replaced chunks' extras. The last
 * chunks [region, region_end) are those the build's waiting chunks replace (`region` SIZE_MAX with
 * none waiting); `gone` the replaced ids no made chunk stands for. */
typedef struct walk
{
    litryn_allocator scratch;
    const litryn_driver_sequence *last;
    const litryn_driver_stage *stage;
    litryn_driver_build build;
    size_t sums[LITRYN_DRIVER_SPACES];
    unsigned char *handed; /* prefix_size bytes; NULL for zero. */
    bool same, index_same;
    litryn_vector splices;
    size_t replaced_bytes;
    size_t region, region_end;
    litryn_vector gone, candidates;
    litryn_u64 label;      /* The label of the build's last chunk, placed or waiting; 0 for none. */
    litryn_vector crowded; /* The first chunks of made runs given no free label (relabel). */
    litryn_driver_report *report;
    bool cold; /* Verify met a taken chunk the stage could not make alone (cold_compare). */
} walk;

/* The prefix value the last sequence handed into its chunk j. */
static const void *handed_into(const litryn_driver_sequence *s, size_t j)
{
    if (!s->prefix_size)
    {
        return NULL;
    }
    if (!j)
    {
        return s->prefix;
    }
    const entry *e = litryn_blocks_get(&s->chunks, j - 1);
    return extra_base(e->extra) + e->extra->prefix_at;
}

/* Whether what the build hands on equals what the last sequence handed into its chunk j. */
static bool converged(const walk *w, size_t j)
{
    size_t bases[LITRYN_DRIVER_SPACES];
    litryn_blocks_prefix(&w->last->chunks, j, bases);
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        if (((w->stage->absolute >> k) & 1u) && w->sums[k] != bases[k])
        {
            return false;
        }
    }
    return !w->last->prefix_size ||
           !memcmp(w->handed, handed_into(w->last, j), w->last->prefix_size);
}

static int by_shape(const void *a, const void *b)
{
    const candidate *x = a;
    const candidate *y = b;
    return x->shape != y->shape ? (x->shape > y->shape) - (x->shape < y->shape)
                                : (x->chunk > y->chunk) - (x->chunk < y->chunk);
}

/* Waiting chunk `i` of the build, as a chunk. */
static void made_chunk(const litryn_driver_build *b, size_t i, litryn_driver_chunk *out);

/* The waiting chunks, which replace the last chunks [region, region_end), each standing for one
 * of those its record equals (found by shape among them alone, so the work follows the run made),
 * backdated; the replaced ids none stands for are gone. Whether every waiting chunk holds the
 * record of the one at its place. */
static litryn_result backdate(walk *w)
{
    const size_t at = w->region;
    const size_t end = w->region_end;
    w->region = SIZE_MAX;
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    const litryn_driver_stage *stage = w->stage;
    pending *p = w->build.chunks.data;
    const size_t n = w->build.chunks.length;
    litryn_vector_clear(&w->candidates);
    if (stage->equal && n)
    {
        TRY(litryn_vector_reserve(&w->candidates, end - at));
        for (size_t j = at; j < end; ++j)
        {
            litryn_driver_chunk was;
            chunk_of(w->last, litryn_blocks_get(&w->last->chunks, j), j, &was);
            candidate c = {.chunk = j};
            stage->shape(stage->user, &was, &c.shape);
            TRY(litryn_vector_append(&w->candidates, &c, 1));
        }
        candidate *c = w->candidates.data;
        const size_t m = w->candidates.length;
        if (m > 1)
        {
            qsort(c, m, sizeof(*c), by_shape);
        }
        for (size_t i = 0; i < n; ++i)
        {
            litryn_driver_chunk now;
            made_chunk(&w->build, i, &now);
            litryn_u64 shape = 0;
            stage->shape(stage->user, &now, &shape);
            size_t lo = 0;
            size_t hi = m;
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (c[mid].shape < shape)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            for (; lo < m && c[lo].shape == shape; ++lo)
            {
                if (c[lo].stood)
                {
                    continue;
                }
                litryn_driver_chunk was;
                chunk_of(w->last, litryn_blocks_get(&w->last->chunks, c[lo].chunk), c[lo].chunk,
                         &was);
                bool equal = false;
                ++w->report->equal_calls;
                TRY(stage->equal(stage->user, &now, &was, &equal));
                if (!equal)
                {
                    continue;
                }
                if (was.record)
                {
                    w->build.records->hold(w->build.records->user, was.record);
                }
                if (p[i].record)
                {
                    w->build.records->drop(w->build.records->user, p[i].record);
                }
                p[i].record = was.record;
                p[i].id = was.id;
                p[i].backdated = true;
                c[lo].stood = true;
                ++w->report->backdated;
                break;
            }
        }
    }
    /* The candidates, when found, in any order; else the replaced chunks. */
    const candidate *c = w->candidates.data;
    const size_t m = w->candidates.length;
    for (size_t i = 0; i < (m ? m : end - at); ++i)
    {
        const size_t j = m ? c[i].chunk : at + i;
        const entry *e = litryn_blocks_get(&w->last->chunks, j);
        const litryn_u64 id = e->extra ? e->extra->id : 0;
        if (id && !(m && c[i].stood))
        {
            TRY(litryn_vector_append(&w->gone, &id, 1));
        }
        if (n == end - at && (e->extra ? e->extra->record : NULL) != p[j - at].record)
        {
            w->same = false;
        }
    }
    return LITRYN_OK;
}

/* Every chunk of [first, end) made again as the stage would make it now and compared with the
 * one taken: the oracle of litryn_driver_stage.verify. */
static litryn_result verify(walk *w, size_t first, size_t end)
{
    const litryn_driver_stage *stage = w->stage;
    const size_t prefix_size = w->last->prefix_size;
    size_t sums[LITRYN_DRIVER_SPACES];
    memcpy(sums, w->sums, sizeof(sums));
    const void *handed = w->handed;
    for (size_t j = first; j < end; ++j)
    {
        litryn_driver_build scratch;
        TRY(litryn_driver_build_init_records(&scratch, w->scratch, prefix_size, handed,
                                             w->build.records, NULL));
        size_t to = j + 1;
        bool made = false;
        litryn_result s =
            stage->make(stage->user, &scratch, j, &to, LITRYN_DRIVER_VERIFY, handed, sums, &made);
        litryn_driver_chunk was;
        chunk_of(w->last, litryn_blocks_get(&w->last->chunks, j), j, &was);
        if (s == LITRYN_OK && made && (to != j + 1 || scratch.chunks.length != 1))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (s == LITRYN_OK && made)
        {
            litryn_driver_chunk now;
            made_chunk(&scratch, 0, &now);
            bool equal = same_chunk(&now, &was, prefix_size);
            if (equal && (now.record || was.record))
            {
                ++w->report->equal_calls;
                s = stage->equal(stage->user, &now, &was, &equal);
            }
            if (s == LITRYN_OK && !equal)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* The taken chunk is not what it would be. */
            }
        }
        litryn_driver_build_destroy(&scratch);
        TRY(s);
        /* What cannot be made alone is checked by the whole sequence made cold beside the walk
         * (cold_compare): the check never changes what the walk does, so a walk under verify takes
         * what one without it takes. */
        if (!made && !stage->cold)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Nothing could check it. */
        }
        w->cold |= !made;
        w->report->verified += made;
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            sums[k] += was.count[k];
        }
        handed = was.prefix ? was.prefix : handed;
    }
    return LITRYN_OK;
}

/* Chunks [first, end) of the last sequence taken by reference. */
static litryn_result take(walk *w, size_t first, size_t end)
{
    size_t from[LITRYN_DRIVER_SPACES];
    size_t to[LITRYN_DRIVER_SPACES];
    TRY(backdate(w));
    if (w->stage->verify)
    {
        TRY(verify(w, first, end));
    }
    TRY(flush(&w->build));
    TRY(litryn_blocks_share(&w->build.placed, &w->last->chunks, first, end - first));
    litryn_blocks_prefix(&w->last->chunks, first, from);
    litryn_blocks_prefix(&w->last->chunks, end, to);
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        w->sums[k] += to[k] - from[k];
    }
    if (w->handed)
    {
        memcpy(w->handed, handed_into(w->last, end), w->last->prefix_size);
    }
    w->label = end > first ? label_of(&w->last->chunks, end - 1) : w->label;
    w->report->taken += end - first;
    ++w->report->runs;
    return LITRYN_OK;
}

/* Waiting chunk `i` of the build, as a chunk. */
static void made_chunk(const litryn_driver_build *b, size_t i, litryn_driver_chunk *out)
{
    const pending *p = (const pending *)b->chunks.data + i;
    /* A vector nothing was appended to holds no array: no offset is taken into it. */
    *out = (litryn_driver_chunk){
        .identity = p->identity,
        .identities =
            p->identity_count ? (const litryn_u64 *)b->identities.data + p->first_identity : NULL,
        .identity_count = 1 + p->identity_count,
        .reads = p->read_count ? (const litryn_driver_read *)b->reads.data + p->first_read : NULL,
        .read_count = p->read_count,
        .values = b->values.data,
        .prefix =
            b->prefix_size ? (const unsigned char *)b->prefixes.data + i * b->prefix_size : NULL,
        .id = p->id,
        .record = p->record,
        .flags = p->flags};
    memcpy(out->count, p->count, sizeof(out->count));
}

/* Whether two chunks are made from the same nodes and read the same names. */
static bool same_keys(const litryn_driver_chunk *x, const litryn_driver_chunk *y)
{
    if (x->identity != y->identity || x->identity_count != y->identity_count ||
        (x->identity_count > 1 &&
         memcmp(x->identities, y->identities, (x->identity_count - 1) * sizeof(litryn_u64))) ||
        x->read_count != y->read_count)
    {
        return false;
    }
    for (size_t r = 0; r < x->read_count; ++r)
    {
        if (x->reads[r].name != y->reads[r].name)
        {
            return false;
        }
    }
    return true;
}

/* Last chunks [at, *end) made again by the stage, as any number of chunks; *end as far as the
 * stage made them. */
static litryn_result make(walk *w, size_t at, size_t *to, unsigned why, bool *made)
{
    const size_t before = build_count(&w->build);
    const size_t waiting = w->build.chunks.length;
    const size_t asked = *to;
    TRY(w->stage->make(w->stage->user, &w->build, at, to, why, w->handed, w->sums, made));
    if (!*made)
    {
        return LITRYN_OK;
    }
    const size_t end = *to;
    if (end < asked || end > w->last->chunks.count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t after = build_count(&w->build);
    if (after < before || w->build.chunks.length != waiting + (after - before))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A stage appends chunks, nothing else. */
    }
    const size_t count = after - before;
    /* Compared as the oracle compares, each with the one at its place when as many. */
    bool same = count == end - at;
    bool keyed = same;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_driver_chunk now;
        made_chunk(&w->build, waiting + i, &now);
        if (keyed)
        {
            litryn_driver_chunk was;
            chunk_of(w->last, litryn_blocks_get(&w->last->chunks, at + i), at + i, &was);
            same = same && same_chunk(&now, &was, w->last->prefix_size);
            keyed = same_keys(&now, &was);
        }
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            w->sums[k] += now.count[k];
        }
        if (w->handed && i + 1 == count)
        {
            memcpy(w->handed, now.prefix, w->last->prefix_size);
        }
    }
    for (size_t j = at; j < end; ++j)
    {
        const entry *replaced = litryn_blocks_get(&w->last->chunks, j);
        w->replaced_bytes += replaced->extra ? replaced->extra->bytes : 0;
    }
    /* Labels: a run made from and reading what it replaced keeps its labels, so the index holds;
     * other made chunks are labelled evenly between their neighbours', or all with the left one's
     * when there is no room, for the commit to relabel. */
    pending *placed = (pending *)w->build.chunks.data + waiting;
    if (keyed)
    {
        for (size_t i = 0; i < count; ++i)
        {
            placed[i].label = label_of(&w->last->chunks, at + i);
        }
    }
    else if (count)
    {
        const litryn_u64 next =
            end < w->last->chunks.count ? label_of(&w->last->chunks, end) : LABEL_END;
        const litryn_u64 step = (next - w->label) / ((litryn_u64)count + 1);
        if (!step)
        {
            TRY(litryn_vector_append(&w->crowded, &before, 1));
        }
        for (size_t i = 0; i < count; ++i)
        {
            placed[i].label = w->label + (i + 1) * step;
        }
    }
    w->label = count ? placed[count - 1].label : w->label;
    w->same = w->same && same;
    if (w->region == SIZE_MAX)
    {
        w->region = at;
    }
    w->region_end = end;
    if (!keyed)
    {
        w->index_same = false;
        const splice made_here = {.at = at, .end = end, .made_at = before, .made = count};
        TRY(litryn_vector_append(&w->splices, &made_here, 1));
    }
    w->report->made += count;
    return LITRYN_OK;
}

size_t litryn_driver_sequence_named(const litryn_driver_sequence *s, litryn_u64 identity)
{
    if (!s)
    {
        return SIZE_MAX;
    }
    litryn_key_cursor c;
    litryn_key_cursor_seek(s->ids, (litryn_key_pair){.key = identity}, &c);
    const litryn_key_pair *p = litryn_key_cursor_get(&c);
    /* The least label of the identity's is its first chunk. */
    return p && p->key == identity ? labelled(s, p->label) : SIZE_MAX;
}

static int by_index(const void *a, const void *b)
{
    const size_t x = *(const size_t *)a;
    const size_t y = *(const size_t *)b;
    return (x > y) - (x < y);
}

litryn_result litryn_driver_sequence_readers(const litryn_driver_sequence *s, litryn_u64 low,
                                             litryn_u64 high, litryn_vector *chunks)
{
    if (!s || !chunks || chunks->element_size != sizeof(size_t))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (low >= high)
    {
        return LITRYN_OK;
    }
    const size_t first = chunks->length;
    litryn_key_cursor c;
    litryn_key_cursor_seek(s->names, (litryn_key_pair){.key = low}, &c);
    for (const litryn_key_pair *p = litryn_key_cursor_get(&c); p && p->key < high;
         litryn_key_cursor_next(&c), p = litryn_key_cursor_get(&c))
    {
        const size_t chunk = labelled(s, p->label);
        TRY(litryn_vector_append(chunks, &chunk, 1));
    }
    size_t *found = (size_t *)chunks->data + first;
    const size_t n = chunks->length - first;
    if (n > 1)
    {
        qsort(found, n, sizeof(*found), by_index);
    }
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i)
    {
        if (!kept || found[kept - 1] != found[i])
        {
            found[kept++] = found[i];
        }
    }
    chunks->length = first + kept;
    return LITRYN_OK;
}

static int by_chunk(const void *a, const void *b)
{
    const dirty *x = a;
    const dirty *y = b;
    return x->chunk != y->chunk ? (x->chunk > y->chunk) - (x->chunk < y->chunk)
                                : (x->why > y->why) - (x->why < y->why);
}

/* The chunks the change names and those a read of which changed, ascending, each once: named
 * before read. */
static litryn_result dirty_chunks(walk *w, const litryn_driver_change *change, litryn_vector *out)
{
    const litryn_driver_sequence *last = w->last;
    litryn_key_cursor c;
    for (size_t k = 0; k < change->count; ++k)
    {
        const litryn_u64 id = change->identities[k];
        litryn_key_cursor_seek(last->ids, (litryn_key_pair){.key = id}, &c);
        for (const litryn_key_pair *p = litryn_key_cursor_get(&c); p && p->key == id;
             litryn_key_cursor_next(&c), p = litryn_key_cursor_get(&c))
        {
            const dirty d = {.chunk = labelled(last, p->label), .why = LITRYN_DRIVER_NAMED};
            TRY(litryn_vector_append(out, &d, 1));
        }
    }
    /* The names read in the changed ranges (every name with none stated), each once, ascending:
     * a range below the names met already is read from past them. */
    const litryn_u64 *ranges = w->stage->changed;
    const size_t range_count = ranges ? w->stage->changed_count : 1;
    litryn_u64 floor = 0;
    bool done = false;
    for (size_t r = 0; !done && r < range_count; ++r)
    {
        const litryn_u64 low = ranges && ranges[2 * r] > floor ? ranges[2 * r] : floor;
        litryn_key_cursor_seek(last->names, (litryn_key_pair){.key = low}, &c);
        const litryn_key_pair *p = litryn_key_cursor_get(&c);
        while (p && (!ranges || p->key < ranges[2 * r + 1]))
        {
            const litryn_u64 name = p->key;
            const unsigned char *value = NULL;
            size_t length = 0;
            bool known = false;
            TRY(w->stage->read(w->stage->user, name, &value, &length, &known));
            for (; p && p->key == name; litryn_key_cursor_next(&c), p = litryn_key_cursor_get(&c))
            {
                const size_t chunk = labelled(last, p->label);
                const entry *e = litryn_blocks_get(&last->chunks, chunk);
                const litryn_driver_read *x = extra_reads(e->extra);
                const unsigned char *values = extra_values(e->extra);
                bool changed = !known;
                for (size_t k = 0; !changed && k < e->extra->read_count; ++k)
                {
                    changed = x[k].name == name &&
                              (x[k].length != length ||
                               (length && memcmp(values + x[k].value, value, length)));
                }
                ++w->report->reads;
                if (changed)
                {
                    const dirty d = {.chunk = chunk, .why = LITRYN_DRIVER_READ};
                    TRY(litryn_vector_append(out, &d, 1));
                }
            }
            done = name == UINT64_MAX;
            floor = done ? name : name + 1;
        }
    }
    dirty *d = out->data;
    if (out->length > 1)
    {
        qsort(d, out->length, sizeof(*d), by_chunk);
    }
    size_t kept = 0;
    for (size_t i = 0; i < out->length; ++i)
    {
        if (!kept || d[kept - 1].chunk != d[i].chunk)
        {
            d[kept++] = d[i];
        }
    }
    out->length = kept;
    return LITRYN_OK;
}

static litryn_result run(walk *w, const dirty *d, size_t m)
{
    const size_t n = w->last->chunks.count;
    size_t j = 0;
    size_t k = 0;
    bool settled = true; /* What the build hands on equals the last's at j. */
    while (j < n)
    {
        const size_t next = k < m ? d[k].chunk : n;
        if (settled && j < next)
        {
            /* Every chunk to the next dirty one is the last's. */
            TRY(take(w, j, next));
            j = next;
            continue;
        }
        const unsigned why = k < m && d[k].chunk == j ? d[k++].why : LITRYN_DRIVER_HANDED;
        size_t end = j + 1;
        /* The named chunks after it with none between: one run, made in their place together. */
        while (why == LITRYN_DRIVER_NAMED && k < m && d[k].chunk == end &&
               d[k].why == LITRYN_DRIVER_NAMED)
        {
            ++k;
            ++end;
        }
        bool made = false;
        const size_t asked = end;
        TRY(make(w, j, &end, why, &made));
        if (!made)
        {
            w->report->outcome = LITRYN_DRIVER_WHOLE;
            return LITRYN_OK;
        }
        w->report->replaced += why == LITRYN_DRIVER_NAMED ? asked - j : 0;
        w->report->read_dirty += why == LITRYN_DRIVER_READ;
        /* Dirty chunks the stage made on to are made. */
        while (k < m && d[k].chunk < end)
        {
            w->report->replaced += d[k].why == LITRYN_DRIVER_NAMED;
            w->report->read_dirty += d[k].why == LITRYN_DRIVER_READ;
            ++k;
        }
        j = end;
        settled = converged(w, j);
    }
    return LITRYN_OK;
}

/* The oracle for what verify could not make alone: the sequence the stage makes cold
 * (litryn_driver_stage.cold), compared with the walk's `made` chunk for chunk, each record by
 * `equal`; a difference refuses the walk. */
static litryn_result cold_compare(litryn_allocator allocator, const litryn_driver_stage *stage,
                                  const litryn_driver_sequence *made, litryn_driver_report *report)
{
    litryn_driver_sequence *cold = NULL;
    litryn_result s = stage->cold(stage->user, allocator, &cold);
    const size_t n = s == LITRYN_OK ? litryn_driver_sequence_count(made) : 0;
    if (s == LITRYN_OK &&
        (!cold || litryn_driver_sequence_count(cold) != n ||
         cold->prefix_size != made->prefix_size ||
         (made->prefix_size && memcmp(cold->prefix, made->prefix, made->prefix_size))))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_driver_cursor x;
    litryn_driver_cursor y;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(made, 0, &x) : s;
    s = s == LITRYN_OK ? litryn_driver_cursor_begin(cold, 0, &y) : s;
    for (size_t j = 0; s == LITRYN_OK && j < n; ++j)
    {
        litryn_driver_chunk a;
        litryn_driver_chunk b;
        if (!litryn_driver_cursor_chunk(&x, &a) || !litryn_driver_cursor_chunk(&y, &b))
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        bool equal = same_chunk(&b, &a, made->prefix_size);
        if (equal && (a.record || b.record))
        {
            ++report->equal_calls;
            s = stage->equal(stage->user, &b, &a, &equal);
        }
        s = s == LITRYN_OK && !equal ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        ++report->verified_cold;
        litryn_driver_cursor_next(&x);
        litryn_driver_cursor_next(&y);
    }
    litryn_driver_sequence_drop(cold);
    return s;
}

litryn_result litryn_driver_walk(litryn_allocator allocator, const litryn_driver_sequence *last,
                                 const litryn_driver_change *change,
                                 const litryn_driver_stage *stage, litryn_driver_report *report,
                                 litryn_driver_sequence **out)
{
    if (!litryn_allocator_is_valid(allocator) || !last || !change ||
        (change->count && !change->identities) || !stage || !stage->make || !stage->read ||
        !stage->shape != !stage->equal || (stage->verify && last->records && !stage->equal) ||
        !report || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *report = (litryn_driver_report){.outcome = LITRYN_DRIVER_TAKEN};
    walk w = {.scratch = allocator,
              .last = last,
              .stage = stage,
              .same = true,
              .index_same = true,
              .region = SIZE_MAX,
              .report = report};
    /* None of the vectors allocates until appended to. */
    litryn_vector found;
    litryn_result s = litryn_vector_init(&found, allocator, sizeof(dirty), _Alignof(dirty));
    s = s == LITRYN_OK ? litryn_vector_init(&w.splices, allocator, sizeof(splice), _Alignof(splice))
                       : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&w.gone, allocator, sizeof(litryn_u64), _Alignof(litryn_u64))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&w.candidates, allocator, sizeof(candidate), _Alignof(candidate))
            : s;
    s = s == LITRYN_OK ? litryn_vector_init(&w.crowded, allocator, sizeof(size_t), _Alignof(size_t))
                       : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (last->prefix_size)
    {
        s = litryn_allocate(allocator, last->prefix_size, ALIGN, (void **)&w.handed);
        if (s == LITRYN_OK)
        {
            memcpy(w.handed, last->prefix, last->prefix_size);
        }
    }
    s = s == LITRYN_OK ? dirty_chunks(&w, change, &found) : s;
    if (s == LITRYN_OK)
    {
        /* Made with the last sequence's allocator, which its holders outlive, so that its
         * chunks are shared. */
        s = litryn_driver_build_init_records(&w.build, last->allocator, last->prefix_size,
                                             last->prefix, last->records, stage->ids);
        if (s == LITRYN_OK)
        {
            s = run(&w, found.data, found.length);
            if (s == LITRYN_OK && report->outcome != LITRYN_DRIVER_WHOLE)
            {
                s = backdate(&w); /* The chunks made last, to the end. */
            }
            if (s != LITRYN_OK || report->outcome == LITRYN_DRIVER_WHOLE || w.same)
            {
                litryn_driver_build_destroy(&w.build);
            }
        }
    }
    litryn_vector_destroy(&found);
    if (w.handed)
    {
        litryn_deallocate(allocator, w.handed, last->prefix_size, ALIGN);
    }
    if (s == LITRYN_OK && report->outcome != LITRYN_DRIVER_WHOLE && w.same)
    {
        /* Every made chunk is the one it replaced: the last sequence is the new one. */
        report->index_shared = true;
        report->held = true;
        litryn_driver_sequence_hold(last);
        *out = (litryn_driver_sequence *)(void *)last;
    }
    else if (s == LITRYN_OK && report->outcome != LITRYN_DRIVER_WHOLE)
    {
        report->index_shared = w.index_same;
        /* The extras it holds: the last one's, but the replaced ones', and its made ones'. */
        w.build.extra_bytes += last->extra_bytes - w.replaced_bytes;
        index_from from = {.last = last,
                           .shared = w.index_same,
                           .splices = w.splices.data,
                           .count = w.splices.length,
                           .crowded = w.crowded.data,
                           .crowded_count = w.crowded.length,
                           .scratch = allocator,
                           .gone = w.gone.data,
                           .gone_count = w.gone.length};
        s = commit(&w.build, &from, out);
        if (s == LITRYN_OK)
        {
            report->relabelled = from.relabelled;
            report->gone =
                (litryn_driver_change){.identities = (*out)->gone, .count = (*out)->gone_count};
        }
    }
    if (s == LITRYN_OK && *out && stage->verify)
    {
        s = litryn_driver_sequence_check(*out);
        if (s != LITRYN_OK)
        {
            litryn_driver_sequence_drop(*out);
            *out = NULL;
        }
    }
    if (s == LITRYN_OK && *out && w.cold)
    {
        s = cold_compare(allocator, stage, *out, report);
        if (s != LITRYN_OK)
        {
            litryn_driver_sequence_drop(*out);
            *out = NULL;
        }
    }
    litryn_vector_destroy(&w.splices);
    litryn_vector_destroy(&w.gone);
    litryn_vector_destroy(&w.candidates);
    litryn_vector_destroy(&w.crowded);
    return s;
}

void litryn_driver_report_count(const litryn_driver_report *report, litryn_stage_count *count)
{
    if (!report || !count)
    {
        return;
    }
    const litryn_stage_count work = {.made = report->made - report->backdated,
                                     .compared =
                                         litryn_stage_sum(report->reads, report->equal_calls),
                                     .walked = report->runs};
    litryn_stage_count_add(count, &work);
}
