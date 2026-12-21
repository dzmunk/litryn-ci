#include "justification_internal.h"

litryn_result litryn_justification_build(litryn_allocator allocator,
                                         const litryn_justification_request *request,
                                         litryn_justification_report *out)
{
    if (!request || !request->composition || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_compose_view view;
    litryn_result status = litryn_line_compose_get(request->composition, &view);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_spacing_build_view(allocator, request, &view, out);
}

const litryn_justification_segment *
litryn_justification_paragraph(const litryn_justification_result *r, size_t paragraph,
                               size_t *ordinal)
{
    if (!litryn_justification_keepable(r) || paragraph == SIZE_MAX)
    {
        return NULL;
    }
    const litryn_justification_segment *g = litryn_spacing_segments(r);
    /* In dense text the paragraph is its own ordinal. Otherwise find the gap or
     * the matching paragraph in the ordered segments, without a second index. */
    size_t lo = 0;
    size_t hi = r->segment_count;
    if (paragraph < hi && g[paragraph].paragraph == paragraph)
    {
        lo = paragraph;
    }
    else
    {
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (g[mid].paragraph < paragraph)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        if (lo == r->segment_count || g[lo].paragraph != paragraph)
        {
            return NULL;
        }
    }
    if (ordinal)
    {
        *ordinal = lo;
    }
    return &g[lo];
}

bool litryn_justification_keepable(const litryn_justification_result *r)
{
    return r && r->keepable;
}

size_t litryn_justification_kept_lines(const litryn_justification_result *r)
{
    return r ? r->kept_lines : 0;
}

size_t litryn_justification_adjusted_spaces(const litryn_justification_result *r)
{
    return r ? r->adjusted_spaces : 0;
}

bool litryn_justification_allocated_by(const litryn_justification_result *r, litryn_allocator a)
{
    return r && r->allocator.user == a.user && r->allocator.allocate == a.allocate &&
           r->allocator.deallocate == a.deallocate;
}

void litryn_justification_retain(litryn_justification_result *r)
{
    ++r->references;
}

bool litryn_justification_equal(const litryn_justification_result *x,
                                const litryn_justification_result *y)
{
    litryn_justification_view a;
    litryn_justification_view b;
    if (litryn_justification_get(x, &a) != LITRYN_OK ||
        litryn_justification_get(y, &b) != LITRYN_OK || a.line_count != b.line_count ||
        a.opportunity_count != b.opportunity_count || a.adjustment_count != b.adjustment_count)
    {
        return false;
    }
    /* Check the bases that a subsequent composition may move, even in a paragraph
     * with no opportunities or adjustments to reveal a wrong number. */
    if (a.segment_count != b.segment_count || (a.segment_count && (!a.segments || !b.segments)))
    {
        return false;
    }
    for (size_t i = 0; i < a.segment_count; ++i)
    {
        const litryn_justification_segment *p = &a.segments[i];
        const litryn_justification_segment *q = &b.segments[i];
        if (p->paragraph != q->paragraph || p->first_line != q->first_line ||
            p->line_count != q->line_count || p->first_cluster != q->first_cluster ||
            p->first_fragment != q->first_fragment)
        {
            return false;
        }
    }
    litryn_justification_reader ra = {.view = &a};
    litryn_justification_reader rb = {.view = &b};
    for (size_t i = 0; i < a.line_count; ++i)
    {
        const litryn_justification_line p = litryn_justification_line_at(&ra, i);
        const litryn_justification_line q = litryn_justification_line_at(&rb, i);
        if (p.input_line != q.input_line || p.natural_advance != q.natural_advance ||
            p.effective_natural_advance != q.effective_natural_advance ||
            p.target_advance != q.target_advance || p.total_stretch != q.total_stretch ||
            p.total_shrink != q.total_shrink || p.math_stretch != q.math_stretch ||
            p.math_shrink != q.math_shrink || p.requested_adjustment != q.requested_adjustment ||
            p.applied_adjustment != q.applied_adjustment || p.residual != q.residual ||
            p.final_advance != q.final_advance || p.first_opportunity != q.first_opportunity ||
            p.opportunity_count != q.opportunity_count ||
            p.first_adjustment != q.first_adjustment || p.adjustment_count != q.adjustment_count ||
            p.justified != q.justified || p.underfull != q.underfull || p.overfull != q.overfull ||
            p.composition_overfull != q.composition_overfull ||
            p.optically_fitted != q.optically_fitted || p.optical_justify != q.optical_justify ||
            p.optical_left != q.optical_left || p.optical_right != q.optical_right)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.opportunity_count; ++i)
    {
        const litryn_spacing_opportunity p = litryn_justification_opportunity_at(&ra, i);
        const litryn_spacing_opportunity q = litryn_justification_opportunity_at(&rb, i);
        if (p.line != q.line || p.cluster != q.cluster || p.kind != q.kind || p.space != q.space ||
            p.origin != q.origin || p.design_advance != q.design_advance ||
            p.line_end_suppressed != q.line_end_suppressed || p.adjustable != q.adjustable ||
            p.stretch != q.stretch || p.shrink != q.shrink)
        {
            return false;
        }
    }
    for (size_t i = 0; i < a.adjustment_count; ++i)
    {
        const litryn_spacing_adjustment p = litryn_justification_adjustment_at(&ra, i);
        const litryn_spacing_adjustment q = litryn_justification_adjustment_at(&rb, i);
        if (p.line != q.line || p.cluster != q.cluster || p.cluster_count != q.cluster_count ||
            p.opportunity != q.opportunity || p.measurement_fragment != q.measurement_fragment ||
            p.kind != q.kind || p.advance_delta != q.advance_delta)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_justification_get(const litryn_justification_result *result,
                                       litryn_justification_view *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_justification_segment *g = litryn_spacing_segments(result);
    const size_t n = result->segment_count;
    const litryn_justification_segment *last = n ? &g[n - 1] : NULL;
    *out = (litryn_justification_view){
        .composition = result->composition,
        .line_count = last ? last->first_line + last->line_count : 0,
        .opportunity_count = last ? last->first_opportunity + last->opportunity_count : 0,
        .adjustment_count = last ? last->first_adjustment + last->adjustment_count : 0,
        .segments = g,
        .segment_count = n,
        .lines = result->flat ? result->lines.data : NULL,
        .opportunities = result->flat ? result->opportunities.data : NULL,
        .adjustments = result->flat ? result->adjustments.data : NULL};
    return LITRYN_OK;
}
