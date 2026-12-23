/* Retained region inputs, exact prefix and suffix comparisons and placement keys. */
#include "paragraph_key.h"
#include "paragraph_optimizer_internal.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Region i of the flow as a plan reads it (litryn_optimizer_region_sample). */
static litryn_optimizer_region_sample sample(const litryn_paragraph_flow *f, size_t i)
{
    return (litryn_optimizer_region_sample){.measure = f->regions[i].measure,
                                            .extent = f->regions[i].extent,
                                            .start = f->region_starts ? f->region_starts[i] : 0,
                                            .first = f->first_kinds ? f->first_kinds[i] : 0,
                                            .first_length =
                                                f->first_kinds ? f->first_lengths[i] : 0};
}

static bool same_region(const litryn_optimizer_region_sample *x,
                        const litryn_optimizer_region_sample *y)
{
    return x->measure == y->measure && x->extent == y->extent && x->start == y->start &&
           x->first == y->first && x->first_length == y->first_length;
}

litryn_result litryn_optimizer_region_store_init(litryn_optimizer_region_store *store,
                                                 litryn_allocator a)
{
    TRY(litryn_vector_init(&store->samples, a, sizeof(litryn_optimizer_region_sample),
                           _Alignof(litryn_optimizer_region_sample)));
    return litryn_vector_init(&store->ranges, a, sizeof(litryn_paragraph_region_range),
                              _Alignof(litryn_paragraph_region_range));
}

void litryn_optimizer_region_store_destroy(litryn_optimizer_region_store *store)
{
    litryn_vector_destroy(&store->ranges);
    litryn_vector_destroy(&store->samples);
}

static litryn_paragraph_region_map mapping(const litryn_optimizer_region_store *s)
{
    return (litryn_paragraph_region_map){.ranges = s->ranges.data, .count = s->ranges.length};
}

const litryn_optimizer_region_sample *
litryn_optimizer_region_at(const litryn_optimizer_region_store *s, size_t position)
{
    return (const litryn_optimizer_region_sample *)s->samples.data +
           litryn_paragraph_region_slot(mapping(s), position);
}

typedef struct region_span
{
    size_t start, end, period;
} region_span;

static region_span span_at(litryn_paragraph_region_map map, size_t count, size_t i)
{
    if (!map.count)
    {
        return (region_span){.end = count, .period = count};
    }
    const size_t k = litryn_paragraph_region_range_at(map, i);
    return (region_span){.start = map.ranges[k].start,
                         .end = k + 1 < map.count ? map.ranges[k + 1].start : count,
                         .period = map.ranges[k].period};
}

/* Compare only the overlap of two runs at a time. Equal periods need one
 * cycle. For unequal periods p and q, agreement over p+q positions proves
 * agreement throughout: the q-cycle then agrees with its shift by p. */
static size_t common(const litryn_optimizer_region_store *a, const litryn_optimizer_region_store *b,
                     bool backwards)
{
    const size_t both = a->count < b->count ? a->count : b->count;
    size_t matched = 0;
    while (matched < both)
    {
        const size_t pos = backwards ? both - 1 - matched : matched;
        const region_span x = span_at(mapping(a), a->count, pos);
        const region_span y = span_at(mapping(b), b->count, pos);
        const size_t start = x.start > y.start ? x.start : y.start;
        const size_t end = x.end < y.end ? x.end : y.end;
        const size_t length = backwards ? pos - start + 1 : end - pos;
        size_t check = x.period;
        if (x.period != y.period)
        {
            check =
                x.period < length && y.period < length - x.period ? x.period + y.period : length;
        }
        for (size_t j = 0; j < length && j < check; ++j)
        {
            const size_t i = backwards ? pos - j : pos + j;
            if (!same_region(litryn_optimizer_region_at(a, i), litryn_optimizer_region_at(b, i)))
            {
                return matched + j;
            }
        }
        matched += length;
    }
    return matched;
}

size_t litryn_optimizer_regions_from(const litryn_optimizer_region_store *a,
                                     const litryn_optimizer_region_store *b)
{
    return a->count != b->count ? SIZE_MAX : a->count - common(a, b, true);
}

litryn_result litryn_optimizer_regions_stage(litryn_optimizer_region_store *store,
                                             const litryn_paragraph_flow *f,
                                             const litryn_optimizer_region_store *old,
                                             size_t *prefix, size_t *suffix)
{
    *prefix = 0;
    *suffix = SIZE_MAX;
    store->count = 0;
    litryn_vector_clear(&store->ranges);
    litryn_vector_clear(&store->samples);
    if (!f)
    {
        return LITRYN_OK;
    }
    const size_t n = litryn_paragraph_region_samples(f);
    TRY(litryn_vector_reserve_exact(&store->samples, n));
    if (f->region_map.count)
    {
        TRY(litryn_vector_append(&store->ranges, f->region_map.ranges, f->region_map.count));
    }
    litryn_optimizer_region_sample *rows = store->samples.data;
    for (size_t i = n; i-- > 0;)
    {
        rows[i] = sample(f, i);
        rows[i].run_end =
            i + 1 < n && same_region(rows + i, rows + i + 1) ? rows[i + 1].run_end : i + 1;
    }
    store->samples.length = n;
    store->count = f->region_count;
    if (old)
    {
        *prefix = common(store, old, false);
        if (store->count == old->count)
        {
            *suffix = *prefix == store->count ? 0 : store->count - common(store, old, true);
        }
    }
    return LITRYN_OK;
}

#define N(value) TRY(litryn_paragraph_key_number(key, cap, (litryn_u64)(value)))

/* Keys follow the logical suffix from its actual phase. Positive lengths
 * encode a constant run. Zero introduces a repeating run and its period.
 * Bands can change after staging and always supply their own explicit rows. */
litryn_result litryn_optimizer_region_key(const litryn_optimizer_region_store *store,
                                          const litryn_paragraph_flow *f, size_t first,
                                          litryn_vector *key, size_t cap)
{
    const size_t count = f->region_count;
    const bool held = !f->span_count && store->count == count;
    for (size_t i = first; i < count;)
    {
        const region_span span = span_at(f->region_map, count, i);
        size_t length = span.end - i;
        size_t period = span.period < length ? span.period : length;
        if (!f->region_map.count)
        {
            if (held)
            {
                length = litryn_optimizer_region_at(store, i)->run_end - i;
            }
            else
            {
                const litryn_optimizer_region_sample at = sample(f, i);
                length = 1;
                while (length < count - i)
                {
                    const litryn_optimizer_region_sample next = sample(f, i + length);
                    if (!same_region(&at, &next))
                    {
                        break;
                    }
                    ++length;
                }
            }
            period = 1;
        }
        if (period > 1)
        {
            N(0);
            N(period);
        }
        N(length);
        for (size_t k = 0; k < period; ++k)
        {
            const litryn_optimizer_region_sample at =
                sample(f, litryn_paragraph_region_slot(f->region_map, i + k));
            N(at.measure);
            N(at.extent);
            N(at.start);
            if (f->first_kinds)
            {
                N(at.first);
                N(at.first_length);
            }
        }
        i += length;
    }
    return LITRYN_OK;
}
