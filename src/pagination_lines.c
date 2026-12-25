/* A flow's view and its lines read by number. */
#include "pagination_internal.h"

litryn_result litryn_flow_composition(litryn_block_layout_reader *blocks,
                                      litryn_line_compose_view *out)
{
    litryn_line_geometry_view geometry;
    litryn_margin_protrusion_view protrusion;
    litryn_tracking_view tracking;
    litryn_font_expansion_view expansion;
    litryn_justification_view spacing;
    TRY(litryn_line_geometry_get(blocks->geometry, &geometry));
    TRY(litryn_margin_protrusion_get(geometry.protrusion, &protrusion));
    TRY(litryn_tracking_get(protrusion.tracking, &tracking));
    TRY(litryn_font_expansion_get(tracking.expansion, &expansion));
    TRY(litryn_justification_get(expansion.justification, &spacing));
    TRY(litryn_line_compose_get(spacing.composition, out));
    const size_t n = blocks->line_count;
    if (geometry.line_count != n || protrusion.line_count != n || tracking.line_count != n ||
        expansion.line_count != n || spacing.line_count != n || out->line_count != n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_flow_get(const litryn_publishing_flow_result *r,
                                         litryn_publishing_flow_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->view;
    return LITRYN_OK;
}

litryn_result litryn_publishing_flow_read(const litryn_publishing_flow_result *r,
                                          litryn_publishing_flow_lines *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_publishing_flow_lines){.flow = r};
    if (r->follows)
    {
        TRY(litryn_block_layout_read(r->view.layout, &out->blocks));
        TRY(litryn_flow_composition(&out->blocks, &out->composed));
        out->measures = litryn_line_compose_lines_read(&out->composed);
    }
    return LITRYN_OK;
}

/* The stretch of its column line `line` of it is set in, NULL for all of it. */
static const line_stretch *stretch_of(const litryn_publishing_flow_result *r,
                                      const litryn_publishing_flow_column *c, size_t line)
{
    if (!c->beside_count)
    {
        return NULL;
    }
    const line_stretch *all = (const line_stretch *)r->beside.data + c->beside_first;
    size_t low = 0;
    size_t high = c->beside_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].line < line)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low < c->beside_count && all[low].line == line ? &all[low] : NULL;
}

litryn_publishing_flow_line litryn_publishing_flow_line_at(litryn_publishing_flow_lines *lines,
                                                           size_t i)
{
    const litryn_publishing_flow_result *r = lines->flow;
    if (!r->follows)
    {
        return ((const litryn_publishing_flow_line *)r->lines.data)[i];
    }
    litryn_publishing_flow_line line = {.input_line = i, .column = SIZE_MAX};
    const litryn_publishing_flow_position at = r->position_at(r->position_user, i);
    if (at.column < r->columns.length)
    {
        /* Checked where it was placed: within its column, whose box is on the page. */
        const litryn_publishing_flow_column *c =
            &((const litryn_publishing_flow_column *)r->columns.data)[at.column];
        const litryn_publishing_column_box *box = &c->box;
        const litryn_block_layout_line input = litryn_block_layout_line_at(&lines->blocks, i);
        line.column = at.column;
        line.block_start = box->top + at.block_start;
        if (at.marks)
        {
            const litryn_block_layout_line marked =
                litryn_block_layout_line_at(&lines->blocks, i + at.marks);
            line.block_start +=
                (marked.baseline - marked.block_start) - (input.baseline - input.block_start);
        }
        line.baseline = line.block_start + (input.baseline - input.block_start);
        line.block_end = line.block_start + (input.block_end - input.block_start);
        line.required_measure =
            litryn_line_compose_read_line(&lines->measures, i).max_inline_advance;
        line.left = box->left;
        line.top = box->top;
        line.right = box->right;
        line.bottom = box->bottom;
        const line_stretch *beside = stretch_of(r, c, i - c->first_line);
        if (beside)
        {
            line.left = beside->left;
            line.right = beside->right;
            line.wrapped = true;
        }
    }
    return line;
}
