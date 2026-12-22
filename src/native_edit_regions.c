#include "native_edit_regions.h"

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* Pass an entire page without visiting individual regions. */
litryn_result litryn_native_edit_regions_after(litryn_native_edit_regions *cursor, size_t p)
{
    if (cursor->index >= cursor->count)
    {
        return LITRYN_OK;
    }
    litryn_inspection_reader *r = &cursor->reader;
    TRY(litryn_inspection_bind_region(r, cursor->index));
    const litryn_inspection_segment *g = r->segments;
    size_t lo = (size_t)(r->regions - g);
    size_t hi = r->segment_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (g[mid].page <= p)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const size_t after = lo == r->segment_count ? cursor->count : g[lo].first_region;
    if (after > cursor->index)
    {
        cursor->index = after;
        cursor->have_first = false;
        cursor->have_next = false;
    }
    return LITRYN_OK;
}

/* Seek to the first region at or past this cluster. Lines whose cells
 * were taken may leave whole segments behind. Charge exactly the same
 * construction visits when passing their records by extent. */
litryn_result litryn_native_edit_regions_seek(litryn_native_edit_regions *cursor, size_t line,
                                              size_t cluster, size_t *visits, size_t limit)
{
    while (cursor->index < cursor->count)
    {
        if (!cursor->have_first)
        {
            TRY(litryn_inspection_bind_region(&cursor->reader, cursor->index));
            const litryn_inspection_segment *g = cursor->reader.regions;
            const size_t i = cursor->index - g->first_region;
            if (g->line + g->extent.max_line < line)
            {
                const size_t skip = g->region_count - i;
                if (*visits > limit || skip > limit - *visits)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                *visits += skip;
                cursor->index += skip;
                continue;
            }
            cursor->first = litryn_inspection_segment_binding(g, i);
            cursor->have_first = true;
        }
        if (cursor->first.line > line ||
            (cursor->first.line == line && cursor->first.cluster >= cluster))
        {
            break;
        }
        if (*visits >= limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++*visits;
        ++cursor->index;
        cursor->have_first = cursor->have_next;
        if (cursor->have_next)
        {
            cursor->first = cursor->next;
            cursor->have_next = false;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_edit_regions_split(litryn_native_edit_regions *cursor, size_t line,
                                               size_t cluster, size_t target, bool *split)
{
    *split = false;
    if (!cursor->have_first || cursor->index + 1 >= cursor->count)
    {
        return LITRYN_OK;
    }
    if (!cursor->have_next)
    {
        const size_t i = cursor->index + 1;
        TRY(litryn_inspection_bind_region(&cursor->reader, i));
        const litryn_inspection_segment *g = cursor->reader.regions;
        cursor->next = litryn_inspection_segment_binding(g, i - g->first_region);
        cursor->have_next = true;
    }
    const litryn_inspection_binding *beside = &cursor->next;
    *split = beside->line == line && beside->cluster == cluster &&
             beside->edit_state == LITRYN_INSPECTION_EDIT_TARGET && beside->edit_target != target;
    return LITRYN_OK;
}
