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

/* Runs of elements, each in order, merged by the first ones left in them. */
typedef struct run_merge
{
    /* Whether element i of run x comes before element j of run y. */
    bool (*before)(const void *context, size_t x, size_t i, size_t y, size_t j);
    const void *context;
    size_t *at, *end; /* Per run its next element, and its end. */
    size_t *heap;     /* The runs that have one, the least next one's first. */
    size_t count;     /* How many have one. */
} run_merge;

/* Whether run x's next element comes before run y's. */
static bool head_before(const run_merge *m, size_t x, size_t y)
{
    return m->before(m->context, x, m->at[x], y, m->at[y]);
}

static void heap_down(run_merge *m, size_t i)
{
    size_t *const heap = m->heap;
    for (;;)
    {
        size_t least = i;
        const size_t l = 2 * i + 1;
        const size_t r = l + 1;
        if (l < m->count && head_before(m, heap[l], heap[least]))
        {
            least = l;
        }
        if (r < m->count && head_before(m, heap[r], heap[least]))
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

/* Begins a merge of the `count` runs whose elements at[] and end[] give. */
static void merge_begin(run_merge *m)
{
    for (size_t k = 0; k < m->count; ++k)
    {
        m->heap[k] = k;
    }
    for (size_t i = m->count / 2; i-- > 0;)
    {
        heap_down(m, i);
    }
}

/* The next elements in order, all of one run: [*from, *to) of run *run, which come before any other
 * run's next one, found by galloping. False when none is left. */
static bool merge_next(run_merge *m, size_t *run, size_t *from, size_t *to)
{
    if (!m->count)
    {
        return false;
    }
    const size_t x = m->heap[0];
    size_t end = m->end[x];
    if (m->count > 1)
    {
        /* The next least head: run x's elements before it go now. */
        size_t y = m->heap[1];
        if (m->count > 2 && head_before(m, m->heap[2], y))
        {
            y = m->heap[2];
        }
        size_t lo = m->at[x] + 1; /* Its head is before y's. */
        size_t step = 1;
        size_t hi = m->before(m->context, x, end - 1, y, m->at[y]) ? end : lo;
        lo = hi == end ? end : lo;
        while (hi < end && m->before(m->context, x, hi, y, m->at[y]))
        {
            lo = hi + 1;
            hi = step < end - hi ? hi + step : end;
            step *= 2;
        }
        /* The first in [lo, hi) not before it (hi when none is). */
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (m->before(m->context, x, mid, y, m->at[y]))
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        end = lo;
    }
    *run = x;
    *from = m->at[x];
    *to = m->at[x] = end;
    if (end == m->end[x])
    {
        m->heap[0] = m->heap[--m->count];
    }
    heap_down(m, 0);
    return true;
}

/* What litryn_edit_run_sort merges. */
typedef struct sorted_items
{
    const unsigned char *items;
    size_t width;
    litryn_edit_before_fn before;
    const void *context;
} sorted_items;

static bool item_before(const void *context, size_t x, size_t i, size_t y, size_t j)
{
    const sorted_items *const s = context;
    (void)x;
    (void)y;
    return s->before(s->context, s->items + i * s->width, s->items + j * s->width);
}

/* Stable natural merge sort. Every order here is total (each ends in an index tie-break), so
 * any correct sort gives the one sorted arrangement; this one merges the runs capture already
 * emits, so nearly ordered input costs about one pass instead of a heapsort. The runs merge at
 * once, by their heads: the least run gives every element before the next least head as one
 * block, so runs that interleave in a few long blocks (a page holding footnotes emits its text and
 * then its notes, every page's of each in order) cost a copy and a few comparisons per block rather
 * than a pass per doubling. */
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
    const sorted_items items = {.items = src, .width = width, .before = before, .context = context};
    run_merge m = {.before = item_before,
                   .context = &items,
                   .at = at,
                   .end = at + runs,
                   .heap = at + 2 * runs,
                   .count = runs};
    size_t k = 0;
    for (size_t i = 0; i < n; ++k)
    {
        m.at[k] = i;
        i = m.end[k] = run_end(src, i, n, width, before, context);
    }
    merge_begin(&m);
    unsigned char *dst = memory;
    size_t o = 0;
    size_t x;
    size_t from;
    size_t to;
    while (merge_next(&m, &x, &from, &to))
    {
        memcpy(dst + o * width, src + from * width, (to - from) * width);
        o += to - from;
    }
    memcpy(base, dst, n * width);
    litryn_deallocate(a, at, 3 * runs * sizeof(size_t), _Alignof(size_t));
    litryn_deallocate(a, memory, n * width, align);
    return LITRYN_OK;
}

/* Whether cell a stands before cell b in an order, `first` saying whether it is painted before it,
 * which decides between two that nothing else does. */
static bool ordered_before(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b,
                           litryn_edit_order_kind kind, bool first)
{
    const bool group = kind == LITRYN_EDIT_BY_GROUP;
    const size_t x = group ? a->navigation_group : a->target;
    const size_t y = group ? b->navigation_group : b->target;
    if (x != y)
    {
        return x < y;
    }
    if (a->start != b->start)
    {
        return a->start < b->start;
    }
    if (!a->length != !b->length)
    {
        return !a->length;
    }
    if (group && a->line != b->line)
    {
        return a->line < b->line;
    }
    /* A broken formula's pieces on its earlier lines follow its own cell. */
    if (!group && a->continuation != b->continuation)
    {
        return b->continuation;
    }
    return first;
}

/* Whether cell b, painted next after a, follows it in an order. */
static bool follows(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b,
                    litryn_edit_order_kind kind)
{
    return ordered_before(a, b, kind, true) &&
           (kind != LITRYN_EDIT_BY_GROUP || a->navigation_group != b->navigation_group ||
            a->start + a->length <= b->start + b->length);
}

bool litryn_edit_follows(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    return follows(a, b, LITRYN_EDIT_BY_TARGET) && follows(a, b, LITRYN_EDIT_BY_GROUP);
}

/* Whether two cells of one target, one after the other in the order by target, stand clear of each
 * other: cells of its text, of one group, the second starting no earlier than the first ends. */
static bool pair_clear(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b)
{
    const bool text_a = a->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                        a->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                        a->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    const bool text_b = b->kind == LITRYN_NATIVE_EDIT_TEXT_CLUSTER ||
                        b->kind == LITRYN_NATIVE_EDIT_SOURCE_BREAK ||
                        b->kind == LITRYN_NATIVE_EDIT_HARDLINE;
    return text_a && text_b && b->start >= a->start + a->length &&
           a->navigation_group == b->navigation_group;
}

bool litryn_edit_cells_clear(const litryn_native_edit_cell *cells, size_t count)
{
    const litryn_native_edit_cell *last = NULL;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_edit_cell *const c = &cells[i];
        if (c->continuation)
        {
            continue;
        }
        if (last && last->target == c->target &&
            ordered_before(last, c, LITRYN_EDIT_BY_TARGET, true) && !pair_clear(last, c))
        {
            return false;
        }
        last = c;
    }
    return true;
}

/* What the orders go by of cell i of a segment, every number the index's. */
static litryn_native_edit_cell ordered_cell(const litryn_native_edit_segment *s, size_t i)
{
    const litryn_native_edit_chunk_cell *const c = &s->cells[i];
    return (litryn_native_edit_cell){.kind = (litryn_native_edit_cell_kind)c->kind,
                                     .target = s->target + c->target,
                                     .navigation_group = s->navigation_group + c->navigation_group,
                                     .start = s->start + c->start,
                                     .length = c->length,
                                     .line = (litryn_u32)(s->line + c->line),
                                     .continuation =
                                         (c->flags & LITRYN_NATIVE_EDIT_CONTINUATION) != 0};
}

/* What litryn_edit_order_make merges: the cells of runs of segments. */
typedef struct ordered_cells
{
    const litryn_native_edit_segment *segments;
    const size_t *segment; /* Per run. */
    litryn_edit_order_kind kind;
} ordered_cells;

static bool cell_before(const void *context, size_t x, size_t i, size_t y, size_t j)
{
    const ordered_cells *const m = context;
    const litryn_native_edit_segment *const s = &m->segments[m->segment[x]];
    const litryn_native_edit_segment *const t = &m->segments[m->segment[y]];
    const litryn_native_edit_cell a = ordered_cell(s, i);
    const litryn_native_edit_cell b = ordered_cell(t, j);
    return ordered_before(&a, &b, m->kind, s->first_cell + i < t->first_cell + j);
}

/* Whether run y, painted next after run x, follows it in an order. */
static bool run_follows(const litryn_native_edit_segment *segments, const litryn_edit_run *x,
                        const litryn_edit_run *y, litryn_edit_order_kind kind)
{
    const litryn_native_edit_cell a = ordered_cell(&segments[x->segment], x->end - 1);
    const litryn_native_edit_cell b = ordered_cell(&segments[y->segment], y->first);
    return follows(&a, &b, kind);
}

/* Where the cells of cell `from`'s group end among cells [from, to) of a segment, in order by
 * group. */
static size_t group_end(const litryn_native_edit_segment *s, size_t from, size_t to)
{
    const litryn_u32 group = s->cells[from].navigation_group;
    if (s->cells[to - 1].navigation_group == group)
    {
        return to;
    }
    size_t lo = from + 1;
    size_t hi = to - 1;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (s->cells[mid].navigation_group == group)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

/* The pieces of the merged runs, in turn. */
static litryn_result pieces_make(run_merge *merge, const ordered_cells *cells,
                                 litryn_vector *pieces)
{
    size_t rank = 0;
    size_t group = 0;
    size_t reach = 0;
    size_t x;
    size_t from;
    size_t to;
    merge_begin(merge);
    while (merge_next(merge, &x, &from, &to))
    {
        const litryn_native_edit_segment *const s = &cells->segments[cells->segment[x]];
        while (from < to)
        {
            const size_t end = cells->kind == LITRYN_EDIT_BY_GROUP ? group_end(s, from, to) : to;
            const size_t here = s->navigation_group + s->cells[from].navigation_group;
            reach = here == group ? reach : 0;
            group = here;
            const litryn_edit_piece piece = {
                .rank = rank, .segment = cells->segment[x], .first = from, .reach = reach};
            const litryn_result r = litryn_vector_push(pieces, &piece, sizeof(piece));
            if (r != LITRYN_OK)
            {
                return r;
            }
            const size_t last = s->start + s->cells[end - 1].start + s->cells[end - 1].length;
            reach = last > reach ? last : reach;
            rank += end - from;
            from = end;
        }
    }
    const litryn_edit_piece past = {.rank = rank};
    const litryn_result r = litryn_vector_push(pieces, &past, sizeof(past));
    return r == LITRYN_OK ? litryn_vector_shrink_exact(pieces) : r;
}

litryn_result litryn_edit_order_make(litryn_allocator a, const litryn_native_edit_segment *segments,
                                     const litryn_edit_run *runs, size_t count,
                                     litryn_edit_order_kind kind, litryn_edit_order *out)
{
    /* The runs of one segment that follow one another in this order are merged as one. */
    size_t merged = count ? 1 : 0;
    bool own = true;
    for (size_t i = 1; i < count; ++i)
    {
        const bool next = run_follows(segments, &runs[i - 1], &runs[i], kind);
        own = own && next;
        merged += !next || runs[i].segment != runs[i - 1].segment;
    }
    if (own)
    {
        return LITRYN_OK;
    }
    if (merged > SIZE_MAX / (4 * sizeof(size_t)))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t *at = NULL;
    litryn_result r =
        litryn_allocate(a, 4 * merged * sizeof(size_t), _Alignof(size_t), (void **)&at);
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t *const segment = at + 3 * merged;
    const ordered_cells cells = {.segments = segments, .segment = segment, .kind = kind};
    run_merge m = {.before = cell_before,
                   .context = &cells,
                   .at = at,
                   .end = at + merged,
                   .heap = at + 2 * merged,
                   .count = merged};
    size_t k = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (!i || runs[i].segment != runs[i - 1].segment ||
            !run_follows(segments, &runs[i - 1], &runs[i], kind))
        {
            segment[k] = runs[i].segment;
            m.at[k++] = runs[i].first;
        }
        m.end[k - 1] = runs[i].end;
    }
    r = litryn_vector_init(&out->pieces, a, sizeof(litryn_edit_piece), _Alignof(litryn_edit_piece));
    r = r == LITRYN_OK ? pieces_make(&m, &cells, &out->pieces) : r;
    litryn_deallocate(a, at, 4 * merged * sizeof(size_t), _Alignof(size_t));
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&out->pieces);
    }
    return r;
}

/* The piece position i is in: the one at *near or the next, where it is given and i is in one of
 * them, else found by halving. */
static const litryn_edit_piece *piece_at(const litryn_edit_order *o, size_t i, size_t *near)
{
    const litryn_edit_piece *const p = o->pieces.data;
    size_t lo = 0;
    size_t hi = o->pieces.length - 1;
    for (size_t k = near ? *near : hi; k < hi && k - *near < 2; ++k)
    {
        if (p[k].rank <= i && i < p[k + 1].rank)
        {
            *near = k;
            return &p[k];
        }
    }
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p[mid].rank <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    if (near)
    {
        *near = lo;
    }
    return &p[lo];
}

size_t litryn_edit_order_cell(const litryn_edit_order *o,
                              const litryn_native_edit_segment *segments, size_t i, size_t *near)
{
    const litryn_edit_piece *const p = piece_at(o, i, near);
    return segments[p->segment].first_cell + p->first + (i - p->rank);
}

size_t litryn_edit_order_reach(const litryn_edit_order *o,
                               const litryn_native_edit_segment *segments, size_t i)
{
    const litryn_edit_piece *const p = piece_at(o, i, NULL);
    const litryn_native_edit_cell c = ordered_cell(&segments[p->segment], p->first + i - p->rank);
    return c.start + c.length > p->reach ? c.start + c.length : p->reach;
}

/* How many parts an order is in: its pieces, or where it is the cells' own the segments. */
static size_t order_parts(const litryn_edit_order *o, size_t segments)
{
    return o->pieces.length ? o->pieces.length - 1 : segments;
}

/* The cells of part k. */
static litryn_edit_run order_part(const litryn_edit_order *o,
                                  const litryn_native_edit_segment *segments, size_t k)
{
    if (!o->pieces.length)
    {
        return (litryn_edit_run){.segment = k, .first = 0, .end = segments[k].count};
    }
    const litryn_edit_piece *const p = (const litryn_edit_piece *)o->pieces.data + k;
    return (litryn_edit_run){
        .segment = p->segment, .first = p->first, .end = p->first + (p[1].rank - p[0].rank)};
}

bool litryn_edit_order_clear(const litryn_edit_order *o, const litryn_native_edit_segment *segments,
                             size_t count)
{
    const size_t parts = order_parts(o, count);
    litryn_native_edit_cell last = {.target = SIZE_MAX};
    for (size_t k = 0; k < parts; ++k)
    {
        litryn_edit_run r = order_part(o, segments, k);
        const litryn_native_edit_segment *const s = &segments[r.segment];
        while (r.first < r.end && s->cells[r.first].flags & LITRYN_NATIVE_EDIT_CONTINUATION)
        {
            ++r.first;
        }
        if (r.first == r.end)
        {
            continue;
        }
        const litryn_native_edit_cell first = ordered_cell(s, r.first);
        if (last.target == first.target && !pair_clear(&last, &first))
        {
            return false;
        }
        while (s->cells[r.end - 1].flags & LITRYN_NATIVE_EDIT_CONTINUATION)
        {
            --r.end;
        }
        last = ordered_cell(s, r.end - 1);
    }
    return true;
}

size_t litryn_edit_order_target(const litryn_edit_order *o,
                                const litryn_native_edit_segment *segments, size_t count, size_t t,
                                size_t cells)
{
    const size_t parts = order_parts(o, count);
    size_t lo = 0;
    size_t hi = parts;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_edit_run r = order_part(o, segments, mid);
        if (segments[r.segment].target + segments[r.segment].cells[r.end - 1].target < t)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == parts)
    {
        return cells;
    }
    const litryn_edit_run r = order_part(o, segments, lo);
    const litryn_native_edit_segment *const s = &segments[r.segment];
    const size_t rank =
        o->pieces.length ? ((const litryn_edit_piece *)o->pieces.data)[lo].rank : s->first_cell;
    lo = r.first;
    hi = r.end;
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
    return rank + (lo - r.first);
}
