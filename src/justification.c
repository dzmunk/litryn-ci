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

size_t litryn_justification_adjusted_spaces(const litryn_justification_result *r)
{
    return r ? r->set.adjusted : 0;
}

/* Whether the lines l and m at hand, with as many opportunities and adjustments, have equal ones.
 */
static bool line_equal(const litryn_justification_reader *ra, const litryn_justification_line *l,
                       const litryn_justification_reader *rb, const litryn_justification_line *m)
{
    for (size_t i = 0; i < l->opportunity_count; ++i)
    {
        const litryn_spacing_opportunity p =
            litryn_justification_opportunity_at(ra, l->first_opportunity + i);
        const litryn_spacing_opportunity q =
            litryn_justification_opportunity_at(rb, m->first_opportunity + i);
        if (p.line != q.line || p.cluster != q.cluster || p.kind != q.kind || p.space != q.space ||
            p.origin != q.origin || p.design_advance != q.design_advance ||
            p.line_end_suppressed != q.line_end_suppressed || p.adjustable != q.adjustable ||
            p.stretch != q.stretch || p.shrink != q.shrink)
        {
            return false;
        }
    }
    for (size_t i = 0; i < l->adjustment_count; ++i)
    {
        const litryn_spacing_adjustment p =
            litryn_justification_adjustment_at(ra, l->first_adjustment + i);
        const litryn_spacing_adjustment q =
            litryn_justification_adjustment_at(rb, m->first_adjustment + i);
        const bool one =
            p.opportunity == SIZE_MAX || q.opportunity == SIZE_MAX
                ? p.opportunity == q.opportunity
                : p.opportunity - l->first_opportunity == q.opportunity - m->first_opportunity;
        if (!one || p.line != q.line || p.cluster != q.cluster ||
            p.cluster_count != q.cluster_count ||
            p.measurement_fragment != q.measurement_fragment || p.kind != q.kind ||
            p.advance_delta != q.advance_delta)
        {
            return false;
        }
    }
    return true;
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
            p.final_advance != q.final_advance || p.opportunity_count != q.opportunity_count ||
            p.adjustment_count != q.adjustment_count || p.justified != q.justified ||
            p.underfull != q.underfull || p.overfull != q.overfull ||
            p.composition_overfull != q.composition_overfull ||
            p.optically_fitted != q.optically_fitted || p.optical_justify != q.optical_justify ||
            p.optical_left != q.optical_left || p.optical_right != q.optical_right ||
            !line_equal(&ra, &p, &rb, &q))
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
    const litryn_line_set *d = &result->set;
    *out =
        (litryn_justification_view){.composition = result->composition,
                                    .line_count = d->total[LITRYN_LINE_STREAM_LINES],
                                    .opportunity_count = d->total[LITRYN_LINE_STREAM_OPPORTUNITIES],
                                    .adjustment_count = d->total[LITRYN_LINE_STREAM_ADJUSTMENTS],
                                    .set = d,
                                    .lines = d->flat ? result->lines->data : NULL,
                                    .opportunities = d->flat ? result->opportunities->data : NULL,
                                    .adjustments = d->flat ? result->adjustments->data : NULL};
    return LITRYN_OK;
}
