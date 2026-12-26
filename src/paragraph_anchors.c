#include "paragraph_optimizer_internal.h"
typedef litryn_optimizer_builder builder;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Objects at their column's top or bottom (LANGUAGE §5; litryn_paragraph_flow.anchors). There
 * are no floats: an object's paragraphs are composed and placed where they are written, keeping
 * with the line after them, their anchor, so a region's fit is the sum it would be with the
 * object held in the region's top or bottom reserve, and an object that does not fit leaves its
 * region short and goes on with its anchor. After the paragraph loop each region's blocks (maximal
 * runs of lines of one edge) move to its top or foot, and its other lines past them. Beside a text
 * wrap a line was composed at the stretch where the search set it, so a line
 * that moves must meet no wrap there nor where it moves to: otherwise the move is refused
 * (LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP) at the object moving it, the first top block after it
 * or the last bottom block before it, or its own. */

static unsigned char edge_of(const builder *b, const litryn_paragraph_optimizer_line *line)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t paragraph = line->selected.paragraph;
    return litryn_paragraph_flow_anchor(f, paragraph);
}

static litryn_layout_unit bottom_of(const litryn_paragraph_flow_line *line)
{
    return line->block_start + line->above + line->below; /* Placed: within its region. */
}

/* The block of lines from `first` (of one edge) in a region ending at `end`: its end, and its
 * extent with its gap (its slot). */
static litryn_result block_at(const builder *b, size_t first, size_t end, litryn_layout_unit extent,
                              size_t *past, litryn_layout_unit *slot)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines = b->result->line_count;
    const unsigned char edge = edge_of(b, &ls[first]);
    size_t last = first;
    while (last + 1 < end && edge_of(b, &ls[last + 1]) == edge)
    {
        ++last;
    }
    const litryn_layout_unit bottom = bottom_of(&ls[last].flow);
    const litryn_layout_unit limit = last + 1 < end ? ls[last + 1].flow.block_start : extent;
    if (bottom < ls[first].flow.block_start || limit < bottom)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its gap: its last paragraph's after-space, as the flow cut it, when it ends there. */
    const size_t paragraph = ls[last].selected.paragraph;
    litryn_layout_unit gap = 0;
    if ((last + 1 == lines || ls[last + 1].selected.paragraph != paragraph) &&
        paragraph < f->spacing_count)
    {
        gap = litryn_paragraph_flow_spacing(f, paragraph).after;
        gap = gap < limit - bottom ? gap : limit - bottom;
    }
    *past = last + 1;
    *slot = bottom - ls[first].flow.block_start + gap;
    return LITRYN_OK;
}

/* The region's lines [first, end), and the table rows among them, the first at or after *row. */
static litryn_result finish_region(builder *b, size_t first, size_t end, size_t region, size_t *row)
{
    litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    litryn_optimizer_foot *feet = b->result->feet.data;
    const size_t rows = b->result->feet.length;
    while (*row < rows && feet[*row].end <= first)
    {
        ++*row;
    }
    const litryn_layout_unit extent = litryn_optimizer_region_extent(b, region);
    /* The blocks' slots, all of the top's and all of the bottom's. */
    litryn_layout_unit tops = 0;
    litryn_layout_unit bottoms = 0;
    for (size_t i = first; i < end;)
    {
        const unsigned char edge = edge_of(b, &ls[i]);
        if (!edge)
        {
            ++i;
            continue;
        }
        litryn_layout_unit slot;
        TRY(block_at(b, i, end, extent, &i, &slot));
        if (edge == LITRYN_FLOW_ANCHOR_TOP)
        {
            tops += slot;
        }
        else
        {
            bottoms += slot;
        }
        if (tops > extent || bottoms > extent)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Placed in the region, so within it. */
        }
    }
    if (!tops && !bottoms)
    {
        return LITRYN_OK;
    }
    litryn_layout_unit tops_before = 0;
    litryn_layout_unit bottoms_before = 0;
    for (size_t i = first; i < end;)
    {
        const unsigned char edge = edge_of(b, &ls[i]);
        litryn_layout_unit shift;
        size_t past = i + 1;
        litryn_layout_unit slot = 0;
        if (!edge)
        {
            /* Below the top's blocks after it, above the bottom's before it. */
            shift = tops - tops_before - bottoms_before;
        }
        else
        {
            TRY(block_at(b, i, end, extent, &past, &slot));
            const litryn_layout_unit height =
                bottom_of(&ls[past - 1].flow) - ls[i].flow.block_start;
            /* Stacked from the top in order, or up from the foot: the bottom's blocks after it
             * below it. */
            const litryn_layout_unit to = edge == LITRYN_FLOW_ANCHOR_TOP
                                              ? tops_before
                                              : extent - (bottoms - bottoms_before - slot) - height;
            shift = to - ls[i].flow.block_start;
            if (edge == LITRYN_FLOW_ANCHOR_TOP)
            {
                tops_before += slot;
            }
            else
            {
                bottoms_before += slot;
            }
        }
        for (size_t k = i; shift && k < past; ++k)
        {
            const litryn_paragraph_flow_line *line = &ls[k].flow;
            const litryn_layout_unit height = line->above + line->below;
            if (litryn_optimizer_meets_wrap(b, region, line->block_start, height) ||
                litryn_optimizer_meets_wrap(b, region, line->block_start + shift, height))
            {
                size_t cause = i;
                if (!edge)
                {
                    /* Moved down by the top's blocks after it, else up by the bottom's before. */
                    const bool down = tops - tops_before > 0;
                    cause = SIZE_MAX;
                    for (size_t j = i; down && j < end && cause == SIZE_MAX; ++j)
                    {
                        cause = edge_of(b, &ls[j]) == LITRYN_FLOW_ANCHOR_TOP ? j : SIZE_MAX;
                    }
                    for (size_t j = i; !down && j > first && cause == SIZE_MAX; --j)
                    {
                        cause =
                            edge_of(b, &ls[j - 1]) == LITRYN_FLOW_ANCHOR_BOTTOM ? j - 1 : SIZE_MAX;
                    }
                    if (cause == SIZE_MAX)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    /* The block's first line. */
                    while (cause > first && edge_of(b, &ls[cause - 1]) == edge_of(b, &ls[cause]))
                    {
                        --cause;
                    }
                }
                b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_ANCHOR_WRAP;
                b->report.paragraph = ls[cause].selected.paragraph;
                return LITRYN_OK;
            }
        }
        for (; *row < rows && feet[*row].end <= past; ++*row)
        {
            feet[*row].used += shift;
        }
        for (; i < past; ++i)
        {
            litryn_paragraph_flow_line *line = &ls[i].flow;
            line->block_start += shift;
            if (line->block_start < 0 || bottom_of(line) > extent)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_anchors_finish(builder *b)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (!f || !f->anchor_count)
    {
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t lines = b->result->line_count;
    size_t row = 0;
    for (size_t i = 0; i < lines;)
    {
        const size_t region = ls[i].flow.region;
        size_t end = i + 1;
        while (end < lines && ls[end].flow.region == region)
        {
            ++end;
        }
        if (end < lines && ls[end].flow.region < region)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Regions ascend: no notes here. */
        }
        if (region < f->region_count)
        {
            TRY(finish_region(b, i, end, region, &row));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
        }
        i = end;
    }
    return LITRYN_OK;
}
