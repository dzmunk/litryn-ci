#include "page_semantic_runs.h"
#include <string.h>

typedef struct litryn_start_run
{
    const litryn_glyph_geometry_line *lines;
    size_t count, base, last;
} litryn_start_run;

/* Sorts n values ascending, bottom-up merges through `scratch` (n values). */
static void sort_sizes(size_t *v, size_t *scratch, size_t n)
{
    for (size_t width = 1; width < n; width *= 2)
    {
        for (size_t lo = 0; lo < n; lo += 2 * width)
        {
            const size_t mid = lo + width < n ? lo + width : n;
            const size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
            size_t i = lo;
            size_t j = mid;
            size_t k = lo;
            while (i < mid && j < hi)
            {
                scratch[k++] = v[j] < v[i] ? v[j++] : v[i++];
            }
            while (i < mid)
            {
                scratch[k++] = v[i++];
            }
            while (j < hi)
            {
                scratch[k++] = v[j++];
            }
        }
        memcpy(v, scratch, n * sizeof(*v));
    }
}

/* Whether a sorted list of starts holds one in [low, high). */
static bool starts_within(const size_t *starts, size_t count, size_t low, size_t high)
{
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (starts[mid] < low)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < count && starts[lo] < high;
}

void litryn_line_starts_destroy(litryn_line_starts *l)
{
    if (l->runs)
    {
        litryn_deallocate(l->allocator, l->runs, l->count * sizeof(*l->runs),
                          _Alignof(litryn_start_run));
        l->runs = NULL;
    }
    if (l->starts)
    {
        litryn_deallocate(l->allocator, l->starts, 2 * l->display->line_count * sizeof(size_t),
                          _Alignof(size_t));
        l->starts = NULL;
    }
}

/* Concatenate each flow's runs in page order. The chunk proves ordering
 * inside a run. Check the joins here, after placement, including the join
 * between body text and notes. Merged views may have no flow records. */
static litryn_result index_runs(litryn_line_starts *l)
{
    const litryn_text_display_view *d = l->display;
    size_t count = 0;
    for (size_t p = 0; p < d->page_count; ++p)
    {
        const litryn_text_display_line_chunk *k = d->page_lines[p].chunk;
        if (k)
        {
            if (!k->ordered_starts || !k->flow_count)
            {
                return LITRYN_OK;
            }
            count += k->flow_count;
        }
    }
    if (!count || count > SIZE_MAX / sizeof(*l->runs))
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_allocate(l->allocator, count * sizeof(*l->runs),
                                      _Alignof(litryn_start_run), (void **)&l->runs);
    if (r != LITRYN_OK)
    {
        return r;
    }
    l->count = count;
    size_t n = 0;
    size_t previous = 0;
    for (unsigned flow = 0; flow < LITRYN_PAGE_FLOWS; ++flow)
    {
        for (size_t p = 0; p < d->page_count; ++p)
        {
            const litryn_text_display_page_lines *at = &d->page_lines[p];
            const litryn_text_display_line_chunk *k = at->chunk;
            for (size_t i = 0; k && i < k->flow_count; ++i)
            {
                const litryn_page_flow_view *v = &k->flows[i];
                if (v->flow != flow)
                {
                    continue;
                }
                const litryn_glyph_geometry_line *lines = k->lines + v->line;
                const size_t first = at->logical + lines[0].logical_start;
                const size_t last = at->logical + lines[v->count - 1].logical_start;
                if (first < previous || last < first)
                {
                    litryn_line_starts_destroy(l);
                    return LITRYN_OK;
                }
                l->runs[n++] = (litryn_start_run){lines, v->count, at->logical, last};
                previous = last;
            }
        }
    }
    if (n != count)
    {
        litryn_line_starts_destroy(l);
    }
    return LITRYN_OK;
}

/* First run reaching low, then its first line starting at low or later. */
static bool run_within(const litryn_line_starts *l, size_t low, size_t high)
{
    size_t lo = 0;
    size_t hi = l->count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (l->runs[mid].last < low)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo == l->count)
    {
        return false;
    }
    const litryn_start_run *run = &l->runs[lo];
    lo = 0;
    hi = run->count - 1;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (run->base + run->lines[mid].logical_start < low)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return run->base + run->lines[lo].logical_start < high;
}

/* Whether a line of the display starts in [low, high). */
static litryn_result starts_in_gap(litryn_line_starts *l, size_t low, size_t high, bool *within)
{
    const size_t lines = l->display->line_count;
    if (!l->starts && !l->runs)
    {
        const litryn_result r = index_runs(l);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    if (l->runs)
    {
        *within = run_within(l, low, high);
        return LITRYN_OK;
    }
    if (!l->starts)
    {
        if (lines > SIZE_MAX / (2 * sizeof(size_t)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_result r = litryn_allocate(l->allocator, 2 * lines * sizeof(size_t),
                                                _Alignof(size_t), (void **)&l->starts);
        if (r != LITRYN_OK)
        {
            return r;
        }
        bool sorted = true;
        size_t k = 0;
        for (size_t p = 0; p < l->display->page_count; ++p)
        {
            const litryn_text_display_page_lines *at = &l->display->page_lines[p];
            for (size_t i = 0; at->chunk && i < at->chunk->count; ++i, ++k)
            {
                l->starts[k] = litryn_text_display_page_logical_start(l->display, p, k);
                sorted = sorted && (!k || l->starts[k - 1] <= l->starts[k]);
            }
        }
        if (!sorted) /* A page's notes, logically past the text, before the next page's text. */
        {
            sort_sizes(l->starts, l->starts + lines, lines);
        }
    }
    *within = starts_within(l->starts, lines, low, high);
    return LITRYN_OK;
}

/* Where the run of a page's lines starting at sorted extent l ends (*next; its extents' end in
 * *to): lines whose extents no other page's line starts between. */
litryn_result litryn_page_run_end(litryn_line_starts *starts, const litryn_page_extent *extents,
                                  size_t n, size_t l, size_t *next, size_t *to)
{
    *to = extents[l].end;
    size_t k = l + 1;
    while (k < n)
    {
        bool within = false;
        if (extents[k].start > *to)
        {
            const litryn_result r = starts_in_gap(starts, *to, extents[k].start, &within);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        if (within)
        {
            break;
        }
        *to = extents[k].end > *to ? extents[k].end : *to;
        ++k;
    }
    *next = k;
    return LITRYN_OK;
}
