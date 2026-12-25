#include "native_edit_order.h"
#include <stdint.h>
#include <string.h>

static size_t run_end(const unsigned char *p, size_t i, size_t n, size_t width,
                      litryn_edit_before_fn before, const void *context)
{
    size_t j = i + 1;
    while (j < n && !before(context, p + j * width, p + (j - 1) * width))
    {
        ++j;
    }
    return j;
}

/* Whether run x's head comes before run y's. */
static bool head_before(const unsigned char *src, const size_t *at, size_t width,
                        litryn_edit_before_fn before, const void *context, size_t x, size_t y)
{
    return before(context, src + at[x] * width, src + at[y] * width);
}

static void heap_down(const unsigned char *src, const size_t *at, size_t width,
                      litryn_edit_before_fn before, const void *context, size_t *heap, size_t count,
                      size_t i)
{
    for (;;)
    {
        size_t least = i;
        const size_t l = 2 * i + 1;
        const size_t r = l + 1;
        if (l < count && head_before(src, at, width, before, context, heap[l], heap[least]))
        {
            least = l;
        }
        if (r < count && head_before(src, at, width, before, context, heap[r], heap[least]))
        {
            least = r;
        }
        if (least == i)
        {
            return;
        }
        const size_t t = heap[i];
        heap[i] = heap[least];
        heap[least] = t;
        i = least;
    }
}

/* Stable natural merge sort. Every order here is total (each ends in an index tie-break), so
 * any correct sort gives the one sorted arrangement; this one merges the runs capture already
 * emits, so nearly ordered input costs about one pass instead of a heapsort. The runs merge at
 * once, by their heads: the least run gives every element before the next least head as one
 * block, found by galloping, so runs that interleave in a few long blocks (a page holding
 * footnotes emits its text and then its notes, every page's of each in order) cost a copy and a
 * few comparisons per block rather than a pass per doubling. */
litryn_result litryn_edit_run_sort(litryn_allocator a, void *base, size_t n, size_t width,
                                   size_t align, litryn_edit_before_fn before, const void *context)
{
    if (!width || n > SIZE_MAX / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char *src = base;
    size_t runs = 0;
    for (size_t i = 0; i < n; i = run_end(src, i, n, width, before, context))
    {
        ++runs;
    }
    if (runs <= 1)
    {
        return LITRYN_OK;
    }
    if (runs > SIZE_MAX / (3 * sizeof(size_t)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    size_t *at = NULL; /* Per run its next element, its end, and the heap of runs by head. */
    const litryn_result result = litryn_allocate(a, n * width, align, &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    const litryn_result s =
        litryn_allocate(a, 3 * runs * sizeof(size_t), _Alignof(size_t), (void **)&at);
    if (s != LITRYN_OK)
    {
        litryn_deallocate(a, memory, n * width, align);
        return s;
    }
    size_t *end = at + runs;
    size_t *heap = end + runs;
    size_t k = 0;
    for (size_t i = 0; i < n; ++k)
    {
        at[k] = i;
        i = end[k] = run_end(src, i, n, width, before, context);
        heap[k] = k;
    }
    for (size_t i = runs / 2; i-- > 0;)
    {
        heap_down(src, at, width, before, context, heap, runs, i);
    }
    unsigned char *dst = memory;
    size_t o = 0;
    size_t count = runs;
    while (count)
    {
        const size_t x = heap[0];
        size_t to = end[x];
        if (count > 1)
        {
            /* The next least head: run x's elements before it go now. */
            size_t y = heap[1];
            if (count > 2 && head_before(src, at, width, before, context, heap[2], y))
            {
                y = heap[2];
            }
            const unsigned char *next = src + at[y] * width;
            size_t lo = at[x] + 1; /* Its head is before next. */
            size_t step = 1;
            size_t hi = lo;
            while (hi < end[x] && before(context, src + hi * width, next))
            {
                lo = hi + 1;
                hi = step < end[x] - hi ? hi + step : end[x];
                step *= 2;
            }
            /* The first in [lo, hi) not before next (hi when none is). */
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (before(context, src + mid * width, next))
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            to = lo;
        }
        memcpy(dst + o * width, src + at[x] * width, (to - at[x]) * width);
        o += to - at[x];
        at[x] = to;
        if (at[x] == end[x])
        {
            heap[0] = heap[--count];
        }
        heap_down(src, at, width, before, context, heap, count, 0);
    }
    memcpy(base, dst, n * width);
    litryn_deallocate(a, at, 3 * runs * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, memory, n * width, align);
    return LITRYN_OK;
}

bool litryn_edit_pair_in_order(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    /* A broken formula's continuations and its own cell, at one start, are put in order by
     * sorting (less): read the general way. */
    if (a->target == b->target && a->start == b->start && (a->continuation || b->continuation))
    {
        return false;
    }
    const bool by_target =
        a->target == b->target && a->start == b->start && (a->length == 0) != (b->length == 0)
            ? a->length == 0
            : a->target < b->target || (a->target == b->target && a->start <= b->start);
    bool by_range = true;
    if (a->navigation_group != b->navigation_group)
    {
        by_range = a->navigation_group < b->navigation_group;
    }
    else if (a->start != b->start)
    {
        by_range = a->start < b->start;
    }
    else if ((a->length == 0) != (b->length == 0))
    {
        by_range = a->length == 0;
    }
    else if (a->line != b->line)
    {
        by_range = a->line < b->line;
    }
    return by_target && by_range &&
           (a->navigation_group != b->navigation_group ||
            b->start + b->length >= a->start + a->length);
}

/* Consecutive cells of one target in the target order: what create_with requires of them. */
bool litryn_edit_pair_in_target(const litryn_native_edit_cell *p, const litryn_native_edit_cell *c)
{
    const bool pk = p->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                    p->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                    p->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    const bool ck = c->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                    c->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                    c->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    return pk && ck && c->start >= p->start + p->length &&
           c->navigation_group == p->navigation_group;
}

static bool slice_before(const void *context, const void *x, const void *y)
{
    const litryn_native_edit_segment *segments = context;
    const litryn_edit_slice *a = x;
    const litryn_edit_slice *b = y;
    const litryn_native_edit_segment *s = &segments[a->segment];
    const litryn_native_edit_segment *t = &segments[b->segment];
    const size_t left = s->target + s->cells[a->first].target;
    const size_t right = t->target + t->cells[b->first].target;
    return left < right || (left == right && s->first_cell + a->first < t->first_cell + b->first);
}

/* Check both orders across every new seam. A reversal within one group
 * requires strictly different starts, so physical cell IDs cannot break
 * a tie differently. Equal targets must remain in paint order. */
litryn_result litryn_edit_slice_order(litryn_allocator a,
                                      const litryn_native_edit_segment *segments,
                                      litryn_edit_slice *slices, size_t count, bool *ordered)
{
    litryn_result r = litryn_edit_run_sort(a, slices, count, sizeof(*slices),
                                           _Alignof(litryn_edit_slice), slice_before, segments);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_native_edit_cell last = {0};
    size_t rank = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_edit_slice *part = &slices[i];
        const litryn_native_edit_segment *s = &segments[part->segment];
        const litryn_native_edit_cell first = litryn_native_edit_segment_cell(s, part->first);
        const bool reversed = i && slices[i - 1].segment > part->segment;
        if (i && (!litryn_edit_pair_in_order(&last, &first) ||
                  (reversed && (last.target == first.target ||
                                (last.navigation_group == first.navigation_group &&
                                 last.start == first.start))) ||
                  (last.target == first.target && !litryn_edit_pair_in_target(&last, &first))))
        {
            *ordered = false;
            return LITRYN_OK;
        }
        last = litryn_native_edit_segment_cell(s, part->end - 1);
        part->rank = rank;
        rank += part->end - part->first;
    }
    return LITRYN_OK;
}

/* Rank to paint order. */
size_t litryn_edit_slice_cell(const litryn_edit_slice *slices, size_t count,
                              const litryn_native_edit_segment *segments, size_t i)
{
    size_t lo = 0;
    size_t hi = count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (slices[mid].rank <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_edit_slice *p = &slices[lo];
    return segments[p->segment].first_cell + p->first + (i - p->rank);
}

/* The rank of the first cell of this target or the next target present. */
size_t litryn_edit_slice_target(const litryn_edit_slice *slices, size_t count,
                                const litryn_native_edit_segment *segments, size_t t, size_t cells)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_native_edit_segment *s = &segments[slices ? slices[mid].segment : mid];
        const size_t last = slices ? s->cells[slices[mid].end - 1].target : s->extent.max_target;
        if (s->target + last < t)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == count)
    {
        return cells;
    }
    const litryn_native_edit_segment *s = &segments[slices ? slices[lo].segment : lo];
    const size_t first = slices ? slices[lo].first : 0;
    const size_t rank = slices ? slices[lo].rank : s->first_cell;
    hi = slices ? slices[lo].end : s->count;
    lo = first;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (s->target + s->cells[mid].target < t)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return rank + (lo - first);
}
