#include "chunk_driver.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct litryn_driver_sequence
{
    litryn_allocator allocator;
    size_t references, bytes;
    litryn_driver_view view;
    const size_t *readers; /* Per read: the chunk that read it. */
};

#define TRY(expression) \
    do \
    { \
        const litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

litryn_result litryn_driver_build_init(litryn_driver_build *b, litryn_allocator allocator,
                                       size_t prefix_size, const void *prefix)
{
    if (!b || !litryn_allocator_is_valid(allocator) || (prefix_size && !prefix))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *b = (litryn_driver_build){.allocator = allocator, .prefix_size = prefix_size};
    litryn_result s = litryn_vector_init(&b->chunks, allocator, sizeof(litryn_driver_chunk),
                                         _Alignof(litryn_driver_chunk));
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
    if (s == LITRYN_OK && prefix_size)
    {
        s = litryn_vector_append(&b->prefixes, prefix, prefix_size);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(b);
    }
    return s;
}

void litryn_driver_build_destroy(litryn_driver_build *b)
{
    if (!b)
    {
        return;
    }
    litryn_vector_destroy(&b->chunks);
    litryn_vector_destroy(&b->identities);
    litryn_vector_destroy(&b->reads);
    litryn_vector_destroy(&b->values);
    litryn_vector_destroy(&b->prefixes);
}

litryn_result litryn_driver_build_chunk(litryn_driver_build *b, litryn_u64 identity,
                                        const size_t count[LITRYN_DRIVER_SPACES],
                                        const void *prefix)
{
    if (!b || !count || (b->prefix_size && !prefix))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_driver_chunk c = {
        .first_identity = b->identities.length, .identity_count = 1, .first_read = b->reads.length};
    memcpy(c.count, count, sizeof(c.count));
    TRY(litryn_vector_reserve(&b->prefixes, b->prefixes.length + b->prefix_size));
    TRY(litryn_vector_reserve(&b->chunks, b->chunks.length + 1));
    TRY(litryn_vector_append(&b->identities, &identity, 1));
    (void)litryn_vector_append(&b->chunks, &c, 1);
    return b->prefix_size ? litryn_vector_append(&b->prefixes, prefix, b->prefix_size) : LITRYN_OK;
}

litryn_result litryn_driver_build_identity(litryn_driver_build *b, litryn_u64 identity)
{
    if (!b || !b->chunks.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_vector_append(&b->identities, &identity, 1));
    ++((litryn_driver_chunk *)b->chunks.data)[b->chunks.length - 1].identity_count;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_read(litryn_driver_build *b, litryn_u64 name, const void *value,
                                       size_t length)
{
    if (!b || !b->chunks.length || (length && !value))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_driver_read r = {.name = name, .value = b->values.length, .length = length};
    TRY(litryn_vector_reserve(&b->reads, b->reads.length + 1));
    TRY(litryn_vector_append(&b->values, value, length));
    TRY(litryn_vector_append(&b->reads, &r, 1));
    ++((litryn_driver_chunk *)b->chunks.data)[b->chunks.length - 1].read_count;
    return LITRYN_OK;
}

/* Chunks [first, first + count) of `last` as they were, with their identities, reads and the
 * prefix values they handed on. */
static litryn_result build_take(litryn_driver_build *b, const litryn_driver_sequence *last,
                                size_t first, size_t count)
{
    if (!b || !last || first > last->view.chunk_count || count > last->view.chunk_count - first ||
        last->view.prefix_size != b->prefix_size)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    const litryn_driver_view *v = &last->view;
    const size_t reads_from = v->chunks[first].first_read;
    const size_t identities_from = v->chunks[first].first_identity;
    const litryn_driver_chunk *end = &v->chunks[first + count - 1];
    const size_t reads = end->first_read + end->read_count - reads_from;
    const size_t identities = end->first_identity + end->identity_count - identities_from;
    const size_t values_from = reads ? v->reads[reads_from].value : 0;
    const size_t values = reads ? v->reads[reads_from + reads - 1].value +
                                      v->reads[reads_from + reads - 1].length - values_from
                                : 0;
    TRY(litryn_vector_reserve(&b->chunks, b->chunks.length + count));
    TRY(litryn_vector_reserve(&b->identities, b->identities.length + identities));
    TRY(litryn_vector_reserve(&b->reads, b->reads.length + reads));
    TRY(litryn_vector_reserve(&b->values, b->values.length + values));
    TRY(litryn_vector_reserve(&b->prefixes, b->prefixes.length + count * b->prefix_size));
    /* Each record moved to the build's numbering: no reservation above fails past here. */
    const size_t read_shift = b->reads.length - reads_from;
    const size_t identity_shift = b->identities.length - identities_from;
    const size_t value_shift = b->values.length - values_from;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_driver_chunk c = v->chunks[first + i];
        c.first_read += read_shift;
        c.first_identity += identity_shift;
        (void)litryn_vector_append(&b->chunks, &c, 1);
    }
    (void)litryn_vector_append(&b->identities, v->identities + identities_from, identities);
    for (size_t i = 0; i < reads; ++i)
    {
        litryn_driver_read r = v->reads[reads_from + i];
        r.value += value_shift;
        (void)litryn_vector_append(&b->reads, &r, 1);
    }
    (void)litryn_vector_append(&b->values, v->values + values_from, values);
    (void)litryn_vector_append(&b->prefixes, v->prefixes + (first + 1) * b->prefix_size,
                               count * b->prefix_size);
    return LITRYN_OK;
}

/* Room for `count` records of `size` bytes after `*at`, aligned to `align`. */
static litryn_result room(size_t *at, size_t count, size_t size, size_t align)
{
    const size_t aligned = (*at + align - 1) / align * align;
    if (aligned < *at || (size && count > (SIZE_MAX - aligned) / size))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    *at = aligned + count * size;
    return LITRYN_OK;
}

litryn_result litryn_driver_build_commit(litryn_driver_build *b, litryn_driver_sequence **out)
{
    if (!b || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t n = b->chunks.length;
    const size_t reads = b->reads.length;
    const size_t names = b->identities.length;
    size_t at = sizeof(litryn_driver_sequence);
    size_t chunks_at = 0;
    size_t identities_at = 0;
    size_t reads_at = 0;
    size_t bases_at = 0;
    size_t readers_at = 0;
    size_t values_at = 0;
    size_t prefixes_at = 0;
    litryn_result s = room(&at, 0, 1, _Alignof(litryn_driver_chunk));
    chunks_at = at;
    s = s == LITRYN_OK ? room(&at, n, sizeof(litryn_driver_chunk), 1) : s;
    s = s == LITRYN_OK ? room(&at, 0, 1, _Alignof(uint64_t)) : s;
    identities_at = at;
    s = s == LITRYN_OK ? room(&at, names, sizeof(litryn_u64), 1) : s;
    s = s == LITRYN_OK ? room(&at, 0, 1, _Alignof(litryn_driver_read)) : s;
    reads_at = at;
    s = s == LITRYN_OK ? room(&at, reads, sizeof(litryn_driver_read), 1) : s;
    bases_at = at;
    s = s == LITRYN_OK && n == SIZE_MAX ? LITRYN_ERROR_OVERFLOW : s;
    s = s == LITRYN_OK && n + 1 > SIZE_MAX / LITRYN_DRIVER_SPACES ? LITRYN_ERROR_OVERFLOW : s;
    s = s == LITRYN_OK ? room(&at, (n + 1) * LITRYN_DRIVER_SPACES, sizeof(size_t), 1) : s;
    readers_at = at;
    s = s == LITRYN_OK ? room(&at, reads, sizeof(size_t), 1) : s;
    values_at = at;
    s = s == LITRYN_OK ? room(&at, b->values.length, 1, 1) : s;
    prefixes_at = at;
    s = s == LITRYN_OK ? room(&at, b->prefixes.length, 1, 1) : s;
    unsigned char *memory = NULL;
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(b->allocator, at, _Alignof(litryn_driver_sequence), (void **)&memory);
    }
    if (s != LITRYN_OK)
    {
        litryn_driver_build_destroy(b);
        return s;
    }
    litryn_driver_sequence *q = (litryn_driver_sequence *)(void *)memory;
    litryn_driver_chunk *chunks = (litryn_driver_chunk *)(void *)(memory + chunks_at);
    litryn_u64 *identities = (litryn_u64 *)(void *)(memory + identities_at);
    litryn_driver_read *read = (litryn_driver_read *)(void *)(memory + reads_at);
    size_t *bases = (size_t *)(void *)(memory + bases_at);
    size_t *readers = (size_t *)(void *)(memory + readers_at);
    unsigned char *values = memory + values_at;
    unsigned char *prefixes = memory + prefixes_at;
    if (n)
    {
        memcpy(chunks, b->chunks.data, n * sizeof(*chunks));
    }
    if (names)
    {
        memcpy(identities, b->identities.data, names * sizeof(*identities));
    }
    if (reads)
    {
        memcpy(read, b->reads.data, reads * sizeof(*read));
    }
    if (b->values.length)
    {
        memcpy(values, b->values.data, b->values.length);
    }
    if (b->prefixes.length)
    {
        memcpy(prefixes, b->prefixes.data, b->prefixes.length);
    }
    /* The bases, derived: each space's counts summed before every chunk. */
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        bases[k] = 0;
    }
    for (size_t i = 0; i < n; ++i)
    {
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            bases[(i + 1) * LITRYN_DRIVER_SPACES + k] =
                bases[i * LITRYN_DRIVER_SPACES + k] + chunks[i].count[k];
        }
        for (size_t r = 0; r < chunks[i].read_count; ++r)
        {
            readers[chunks[i].first_read + r] = i;
        }
    }
    *q = (litryn_driver_sequence){.allocator = b->allocator,
                                  .references = 1,
                                  .bytes = at,
                                  .view = {.chunks = chunks,
                                           .chunk_count = n,
                                           .identities = identities,
                                           .identity_count = names,
                                           .reads = read,
                                           .read_count = reads,
                                           .values = values,
                                           .prefixes = prefixes,
                                           .prefix_size = b->prefix_size,
                                           .bases = bases},
                                  .readers = readers};
    litryn_driver_build_destroy(b);
    *out = q;
    return LITRYN_OK;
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
        litryn_deallocate(q->allocator, q, q->bytes, _Alignof(litryn_driver_sequence));
    }
}

litryn_driver_view litryn_driver_sequence_get(const litryn_driver_sequence *s)
{
    return s ? s->view : (litryn_driver_view){0};
}

size_t litryn_driver_sequence_bytes(const litryn_driver_sequence *s)
{
    return s ? s->bytes : 0;
}

static bool same_chunk(const litryn_driver_view *a, size_t i, const litryn_driver_view *b, size_t j)
{
    const litryn_driver_chunk *x = &a->chunks[i];
    const litryn_driver_chunk *y = &b->chunks[j];
    if (x->identity_count != y->identity_count ||
        memcmp(a->identities + x->first_identity, b->identities + y->first_identity,
               x->identity_count * sizeof(litryn_u64)) ||
        x->read_count != y->read_count || memcmp(x->count, y->count, sizeof(x->count)) ||
        (a->prefix_size && memcmp(a->prefixes + (i + 1) * a->prefix_size,
                                  b->prefixes + (j + 1) * b->prefix_size, a->prefix_size)))
    {
        return false;
    }
    for (size_t r = 0; r < x->read_count; ++r)
    {
        const litryn_driver_read *p = &a->reads[x->first_read + r];
        const litryn_driver_read *q = &b->reads[y->first_read + r];
        if (p->name != q->name || p->length != q->length ||
            (p->length && memcmp(a->values + p->value, b->values + q->value, p->length)))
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
    const litryn_driver_view *x = &a->view;
    const litryn_driver_view *y = &b->view;
    if (x->chunk_count != y->chunk_count || x->read_count != y->read_count ||
        x->prefix_size != y->prefix_size ||
        (x->prefix_size && memcmp(x->prefixes, y->prefixes, x->prefix_size)))
    {
        return false;
    }
    for (size_t i = 0; i < x->chunk_count; ++i)
    {
        if (!same_chunk(x, i, y, i))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_driver_build_reads(litryn_driver_build *b, const litryn_driver_sequence *last,
                                        size_t chunk)
{
    if (!b || !last || chunk >= last->view.chunk_count || !b->chunks.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_driver_view *v = &last->view;
    const litryn_driver_chunk *c = &v->chunks[chunk];
    for (size_t i = 1; i < c->identity_count; ++i)
    {
        TRY(litryn_driver_build_identity(b, v->identities[c->first_identity + i]));
    }
    for (size_t r = 0; r < c->read_count; ++r)
    {
        const litryn_driver_read *x = &v->reads[c->first_read + r];
        TRY(litryn_driver_build_read(b, x->name, v->values + x->value, x->length));
    }
    return LITRYN_OK;
}

/* The walk's state: the build, the sums handed on so far, and whether every chunk made equals the
 * one it replaced. */
typedef struct walk
{
    const litryn_driver_sequence *last;
    const litryn_driver_stage *stage;
    litryn_driver_build build;
    size_t sums[LITRYN_DRIVER_SPACES];
    bool same;
    litryn_driver_report *report;
} walk;

static void add_sums(walk *w, size_t from)
{
    const litryn_driver_chunk *c = w->build.chunks.data;
    for (size_t i = from; i < w->build.chunks.length; ++i)
    {
        for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
        {
            w->sums[k] += c[i].count[k];
        }
    }
}

/* The prefix value the build hands on: the last one it holds. */
static const unsigned char *handed(const walk *w)
{
    return (const unsigned char *)w->build.prefixes.data + w->build.prefixes.length -
           w->build.prefix_size;
}

/* Whether what the build hands on equals what the last sequence handed into its chunk j. */
static bool converged(const walk *w, size_t j)
{
    const litryn_driver_view *l = &w->last->view;
    for (size_t k = 0; k < LITRYN_DRIVER_SPACES; ++k)
    {
        if (((w->stage->absolute >> k) & 1u) &&
            w->sums[k] != l->bases[j * LITRYN_DRIVER_SPACES + k])
        {
            return false;
        }
    }
    return !l->prefix_size || !memcmp(handed(w), l->prefixes + j * l->prefix_size, l->prefix_size);
}

/* Chunk `at` made again by the stage. */
static litryn_result make(walk *w, size_t at, unsigned why, bool *made)
{
    TRY(w->stage->make(w->stage->user, &w->build, at, why, w->build.prefix_size ? handed(w) : NULL,
                       w->sums, made));
    if (!*made)
    {
        return LITRYN_OK;
    }
    if (w->build.chunks.length != at + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* A stage makes one chunk for one. */
    }
    /* Compared as the oracle compares: through a view of the build. */
    const litryn_driver_view now = {.chunks = w->build.chunks.data,
                                    .chunk_count = w->build.chunks.length,
                                    .identities = w->build.identities.data,
                                    .identity_count = w->build.identities.length,
                                    .reads = w->build.reads.data,
                                    .read_count = w->build.reads.length,
                                    .values = w->build.values.data,
                                    .prefixes = w->build.prefixes.data,
                                    .prefix_size = w->build.prefix_size};
    w->same = w->same && same_chunk(&now, at, &w->last->view, at);
    ++w->report->made;
    add_sums(w, at);
    return LITRYN_OK;
}

static int ascending(const void *a, const void *b)
{
    const litryn_u64 x = *(const litryn_u64 *)a;
    const litryn_u64 y = *(const litryn_u64 *)b;
    return (x > y) - (x < y);
}

static bool listed(const litryn_u64 *sorted, size_t count, litryn_u64 identity)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (sorted[mid] < identity)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < count && sorted[lo] == identity;
}

/* Per chunk of the last sequence, one byte: LITRYN_DRIVER_NAMED when the change names it,
 * LITRYN_DRIVER_READ when a read of it changed. `sorted` holds the change's identities. */
static litryn_result dirty_chunks(walk *w, const litryn_driver_change *change, litryn_u64 *sorted,
                                  unsigned char *dirty)
{
    const litryn_driver_view *v = &w->last->view;
    if (change->count)
    {
        memcpy(sorted, change->identities, change->count * sizeof(*sorted));
        qsort(sorted, change->count, sizeof(*sorted), ascending);
    }
    for (size_t j = 0; j < v->chunk_count; ++j)
    {
        const litryn_driver_chunk *c = &v->chunks[j];
        dirty[j] = 0u;
        for (size_t i = 0; !dirty[j] && i < c->identity_count; ++i)
        {
            dirty[j] = listed(sorted, change->count, v->identities[c->first_identity + i])
                           ? LITRYN_DRIVER_NAMED
                           : 0u;
        }
    }
    for (size_t r = 0; r < v->read_count; ++r)
    {
        const size_t chunk = w->last->readers[r];
        if (dirty[chunk])
        {
            continue;
        }
        const unsigned char *value = NULL;
        size_t length = 0;
        bool known = false;
        ++w->report->reads;
        TRY(w->stage->read(w->stage->user, v->reads[r].name, &value, &length, &known));
        if (!known || length != v->reads[r].length ||
            (length && memcmp(value, v->values + v->reads[r].value, length)))
        {
            dirty[chunk] = LITRYN_DRIVER_READ;
        }
    }
    return LITRYN_OK;
}

static litryn_result run(walk *w, const unsigned char *dirty)
{
    const size_t n = w->last->view.chunk_count;
    size_t j = 0;
    bool settled = true; /* What the build hands on equals the last's at j. */
    while (j < n)
    {
        size_t next = j;
        while (next < n && !dirty[next])
        {
            ++next;
        }
        if (settled && j < next)
        {
            /* Every chunk to the next dirty one is the last's. */
            TRY(build_take(&w->build, w->last, j, next - j));
            w->report->taken += next - j;
            add_sums(w, j);
            j = next;
            continue;
        }
        bool made = false;
        TRY(make(w, j, dirty[j] ? dirty[j] : LITRYN_DRIVER_HANDED, &made));
        if (!made)
        {
            w->report->outcome = LITRYN_DRIVER_WHOLE;
            return LITRYN_OK;
        }
        w->report->replaced += dirty[j] == LITRYN_DRIVER_NAMED;
        w->report->read_dirty += dirty[j] == LITRYN_DRIVER_READ;
        ++j;
        settled = converged(w, j);
    }
    return LITRYN_OK;
}

litryn_result litryn_driver_walk(litryn_allocator allocator, const litryn_driver_sequence *last,
                                 const litryn_driver_change *change,
                                 const litryn_driver_stage *stage, litryn_driver_report *report,
                                 litryn_driver_sequence **out)
{
    if (!litryn_allocator_is_valid(allocator) || !last || !change ||
        (change->count && !change->identities) || !stage || !stage->make || !stage->read ||
        !report || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *report = (litryn_driver_report){.outcome = LITRYN_DRIVER_TAKEN};
    const size_t n = last->view.chunk_count;
    walk w = {.last = last, .stage = stage, .same = true, .report = report};
    if (change->count > SIZE_MAX / sizeof(litryn_u64))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    unsigned char *dirty = NULL;
    litryn_u64 *sorted = NULL;
    litryn_result s = n ? litryn_allocate(allocator, n, 1, (void **)&dirty) : LITRYN_OK;
    if (s == LITRYN_OK && change->count)
    {
        s = litryn_allocate(allocator, change->count * sizeof(*sorted), _Alignof(uint64_t),
                            (void **)&sorted);
    }
    if (s == LITRYN_OK)
    {
        s = dirty_chunks(&w, change, sorted, dirty);
    }
    if (sorted)
    {
        litryn_deallocate(allocator, sorted, change->count * sizeof(*sorted), _Alignof(uint64_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_driver_build_init(&w.build, allocator, last->view.prefix_size,
                                     last->view.prefixes);
        if (s == LITRYN_OK)
        {
            s = run(&w, dirty);
            if (s != LITRYN_OK || report->outcome == LITRYN_DRIVER_WHOLE)
            {
                litryn_driver_build_destroy(&w.build);
            }
        }
    }
    if (dirty)
    {
        litryn_deallocate(allocator, dirty, n, 1);
    }
    if (s != LITRYN_OK || report->outcome == LITRYN_DRIVER_WHOLE)
    {
        return s;
    }
    if (w.same)
    {
        /* Every made chunk is the one it replaced: the last sequence is the new one. */
        litryn_driver_build_destroy(&w.build);
        litryn_driver_sequence_hold(last);
        *out = (litryn_driver_sequence *)(void *)last;
        return LITRYN_OK;
    }
    /* Committed with the last sequence's allocator, which its holders outlive. */
    w.build.allocator = last->allocator;
    return litryn_driver_build_commit(&w.build, out);
}
