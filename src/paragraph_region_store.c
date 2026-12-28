/* Retained region inputs, their exact comparison with a flow's and placement keys. */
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
    TRY(litryn_vector_init(&store->ranges, a, sizeof(litryn_paragraph_region_range),
                           _Alignof(litryn_paragraph_region_range)));
    TRY(litryn_vector_init(&store->wraps, a, sizeof(litryn_paragraph_wrap),
                           _Alignof(litryn_paragraph_wrap)));
    return litryn_vector_init(&store->shapes, a, sizeof(litryn_u64), _Alignof(litryn_u64));
}

void litryn_optimizer_region_store_destroy(litryn_optimizer_region_store *store)
{
    litryn_vector_destroy(&store->shapes);
    litryn_vector_destroy(&store->wraps);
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

/* How many regions of a store and a flow are equal from the first on, or `backwards` from the last
 * that both have. Compare only the overlap of two runs at a time. Equal periods need one
 * cycle. For unequal periods p and q, agreement over p+q positions proves
 * agreement throughout: the q-cycle then agrees with its shift by p. */
static size_t common(const litryn_optimizer_region_store *a, const litryn_paragraph_flow *b,
                     bool backwards)
{
    const size_t both = a->count < b->region_count ? a->count : b->region_count;
    size_t matched = 0;
    while (matched < both)
    {
        const size_t pos = backwards ? both - 1 - matched : matched;
        const region_span x = span_at(mapping(a), a->count, pos);
        const region_span y = span_at(b->region_map, b->region_count, pos);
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
            const litryn_optimizer_region_sample now =
                sample(b, litryn_paragraph_region_slot(b->region_map, i));
            if (!same_region(litryn_optimizer_region_at(a, i), &now))
            {
                return matched + j;
            }
        }
        matched += length;
    }
    return matched;
}

static litryn_layout_unit widest(const litryn_paragraph_flow *f)
{
    litryn_layout_unit measure = 0;
    for (size_t i = 0; f->region_count && i < litryn_paragraph_region_samples(f); ++i)
    {
        measure = f->regions[i].measure > measure ? f->regions[i].measure : measure;
    }
    return measure;
}

/* The tallest of the regions from `first` on: the flow's, or the store's without one. */
static litryn_layout_unit tallest(const litryn_optimizer_region_store *was,
                                  const litryn_paragraph_flow *now, size_t first)
{
    const litryn_paragraph_region_map map = now ? now->region_map : mapping(was);
    const size_t count = now ? now->region_count : was->count;
    litryn_layout_unit most = 0;
    for (size_t i = first; i < count;)
    {
        const region_span span = span_at(map, count, i);
        for (size_t r = i; r < span.end && r - i < span.period; ++r)
        {
            const litryn_layout_unit extent = now ? litryn_paragraph_flow_region(now, r).extent
                                                  : litryn_optimizer_region_at(was, r)->extent;
            most = extent > most ? extent : most;
        }
        i = span.end;
    }
    return most;
}

litryn_optimizer_regions_change
litryn_optimizer_columns_changed(const litryn_optimizer_region_store *was,
                                 const litryn_paragraph_flow *now)
{
    litryn_optimizer_regions_change c = {.first = SIZE_MAX};
    if (was->widest != widest(now))
    {
        /* Which lines a paragraph is tried with beside what they meet, and so how far it looks,
         * follows from the widest measure of all (flow_widest). */
        return (litryn_optimizer_regions_change){.first = 0, .end = SIZE_MAX};
    }
    const size_t count = now->region_count;
    const size_t front = common(was, now, false);
    if (front < count || was->count != count)
    {
        c.first = front ? front - 1 : 0;
        c.end = was->count == count ? count - common(was, now, true) : SIZE_MAX;
        /* What no later region held may go on to one of them now, or what one did find none. */
        c.first = tallest(was, NULL, c.first) == tallest(was, now, c.first) ? c.first : 0;
    }
    return c;
}

static void widen(litryn_optimizer_regions_change *c, size_t first, size_t end)
{
    c->first = first < c->first ? first : c->first;
    c->end = end > c->end ? end : c->end;
}

static bool same_wrap(const litryn_paragraph_wrap *x, const litryn_paragraph_wrap *y)
{
    return x->region == y->region && x->top == y->top && x->bottom == y->bottom &&
           x->left == y->left && x->right == y->right && x->column == y->column;
}

litryn_optimizer_regions_change
litryn_optimizer_rooms_changed(const litryn_optimizer_region_store *was,
                               const litryn_paragraph_flow *now,
                               litryn_optimizer_regions_change columns)
{
    litryn_optimizer_regions_change c = columns;
    /* The blocks between those that both lists start and end with alike. */
    const litryn_paragraph_wrap *x = was->wraps.data;
    const litryn_paragraph_wrap *y = now->wraps;
    const size_t both = was->wraps.length < now->wrap_count ? was->wraps.length : now->wrap_count;
    size_t front = 0;
    while (front < both && same_wrap(x + front, y + front))
    {
        ++front;
    }
    size_t back = 0;
    while (back < both - front &&
           same_wrap(x + was->wraps.length - 1 - back, y + now->wrap_count - 1 - back))
    {
        ++back;
    }
    if (front < was->wraps.length - back)
    {
        widen(&c, x[front].region, x[was->wraps.length - back - 1].region + 1);
    }
    if (front < now->wrap_count - back)
    {
        widen(&c, y[front].region, y[now->wrap_count - back - 1].region + 1);
    }
    const litryn_u64 *shapes = was->shapes.data;
    const size_t shaped = was->shapes.length || now->shaped ? now->region_count : 0;
    for (size_t i = 0; i < shaped; ++i)
    {
        if ((i < was->shapes.length ? shapes[i] : 0) != (now->shaped ? now->shaped[i] : 0))
        {
            widen(&c, i, i + 1);
        }
    }
    return c;
}

bool litryn_optimizer_regions_stand(const litryn_optimizer_region_store *was,
                                    const litryn_paragraph_flow *now,
                                    const litryn_optimizer_regions_change *c, size_t from)
{
    const size_t count = now->region_count;
    if (c->first == SIZE_MAX || from < count || !count)
    {
        return c->first == SIZE_MAX || from >= c->end;
    }
    /* Past the regions only the last one's measure is read. */
    return was->count == count && litryn_optimizer_region_at(was, count - 1)->measure ==
                                      litryn_paragraph_flow_region(now, count - 1).measure;
}

litryn_result litryn_optimizer_regions_stage(litryn_optimizer_region_store *store,
                                             const litryn_paragraph_flow *f)
{
    store->count = 0;
    store->widest = store->narrowest = 0;
    litryn_vector_clear(&store->ranges);
    litryn_vector_clear(&store->samples);
    litryn_vector_clear(&store->wraps);
    litryn_vector_clear(&store->shapes);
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
    if (f->wrap_count)
    {
        TRY(litryn_vector_append(&store->wraps, f->wraps, f->wrap_count));
    }
    if (f->shaped)
    {
        TRY(litryn_vector_append(&store->shapes, f->shaped, f->region_count));
    }
    litryn_optimizer_region_sample *rows = store->samples.data;
    for (size_t i = n; i-- > 0;)
    {
        rows[i] = sample(f, i);
        rows[i].run_end =
            i + 1 < n && same_region(rows + i, rows + i + 1) ? rows[i + 1].run_end : i + 1;
        store->narrowest = !store->narrowest || rows[i].measure < store->narrowest
                               ? rows[i].measure
                               : store->narrowest;
    }
    store->samples.length = n;
    store->count = f->region_count;
    store->widest = widest(f);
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
