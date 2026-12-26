#include "page_semantic_runs.h"

/* Whether a line of the display starts in [low, high). */
static bool starts_within(const litryn_text_display_view *d, size_t low, size_t high)
{
    size_t lo = 0;
    size_t hi = d->line_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (litryn_line_compose_line_at(d->composition, mid).logical_start < low)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < d->line_count &&
           litryn_line_compose_line_at(d->composition, lo).logical_start < high;
}

void litryn_page_run_end(const litryn_text_display_view *d, const litryn_page_extent *extents,
                         size_t n, size_t l, size_t *next, size_t *to)
{
    *to = extents[l].end;
    size_t k = l + 1;
    while (k < n && extents[k].flow == extents[l].flow &&
           (extents[k].start <= *to || !starts_within(d, *to, extents[k].start)))
    {
        *to = extents[k].end > *to ? extents[k].end : *to;
        ++k;
    }
    *next = k;
}
