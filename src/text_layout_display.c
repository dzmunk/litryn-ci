#include "text_layout_internal.h"

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Independent check against the actual composition, including empty ranges. */
static bool ordered_lines(const litryn_paragraph_optimizer_view *selected,
                          const litryn_line_compose_view *composed)
{
    litryn_line_compose_line_reader lines = litryn_line_compose_lines_read(composed);
    size_t at = 0;
    for (size_t i = 0; i < selected->paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph read_p =
            litryn_paragraph_optimizer_paragraph_at(selected->result, i);
        const litryn_paragraph_optimizer_paragraph *p = &read_p;
        if (p->input_paragraph != i || p->first_line != at ||
            p->line_count > composed->line_count - at)
        {
            return false;
        }
        for (size_t k = 0; k < p->line_count; ++k)
        {
            if (litryn_line_compose_read_paragraph(&lines, at++) != i)
            {
                return false;
            }
        }
    }
    return at == composed->line_count;
}

litryn_result litryn_layout_display_ranges(const litryn_text_layout_request *q,
                                           const litryn_paragraph_optimizer_report *optimized,
                                           const litryn_line_compose_view *composed,
                                           const litryn_publishing_flow_result *flow,
                                           litryn_u64 plan_was, litryn_text_display_local *local,
                                           litryn_text_display_request *dq)
{
    litryn_paragraph_optimizer_view selected;
    TRY(litryn_paragraph_optimizer_get(optimized->result, &selected));
    if (!selected.paragraph_count || selected.totals->out_of_order)
    {
        return LITRYN_OK;
    }
    if (q->verify_reuse && !ordered_lines(&selected, composed))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    dq->previous = q->previous;
    dq->plan_generation = litryn_paragraph_reuse_generation(q->reuse);
    if (optimized->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was)
    {
        *local = (litryn_text_display_local){.stretches = optimized->stretches,
                                             .plan_generation = plan_was};
        dq->local = local;
    }
    dq->records = q->records;
    if (flow && dq->local)
    {
        litryn_publishing_flow_view placed_flow;
        TRY(litryn_publishing_flow_get(flow, &placed_flow));
        /* A line stands where the last display had it as far as the flow says so. */
        local->lines = placed_flow.line_changes;
        if (!placed_flow.followed)
        {
            local->plan_generation = 0;
        }
    }
    return LITRYN_OK;
}
