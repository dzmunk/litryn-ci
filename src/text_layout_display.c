#include "text_layout_internal.h"

#define TRY(expression) \
    do \
    { \
        litryn_result status_ = (expression); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The optimizer owns its selected paragraphs for the entire layout, including
 * any continuation. Replay emits the selected lines in order. */
static litryn_text_display_plan plan_at(void *user, size_t index)
{
    const litryn_paragraph_selection *p = litryn_paragraph_selection_read(user, index);
    return (litryn_text_display_plan){p->identity, p->line_count ? p->first_line : SIZE_MAX};
}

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

litryn_result litryn_layout_display_signer(
    litryn_allocator a, const litryn_text_layout_request *q,
    const litryn_paragraph_optimizer_report *optimized, const litryn_line_compose_view *composed,
    const litryn_publishing_flow_result *flow, const litryn_pagination_result *pages,
    const litryn_publishing_flow_result *previous_flow, litryn_u64 plan_was,
    litryn_edit_range change, litryn_paragraph_reuse_splice across,
    litryn_text_display_local *local, litryn_paragraph_line_reader *reader,
    litryn_text_display_request *dq, litryn_text_display_signer **signer)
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
    dq->plan_at = plan_at;
    *reader = (litryn_paragraph_line_reader){.result = selected.result};
    dq->plan_user = reader;
    dq->paragraph_identity_count = selected.paragraph_count;
    dq->previous = q->previous;
    dq->plan_generation = litryn_paragraph_reuse_generation(q->reuse);
    if (change.length && optimized->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was)
    {
        *local = (litryn_text_display_local){.paragraph = change.start,
                                             .count = optimized->splice_count,
                                             .lines = optimized->splice_lines,
                                             .lines_was = optimized->splice_lines_was,
                                             .plan_generation = plan_was};
        /* Across a generation no display read: its lines in the one before. */
        if (across.from)
        {
            local->plan_generation = across.from;
            local->lines_was = local->lines_was + across.lines_was >= across.lines
                                   ? local->lines_was + across.lines_was - across.lines
                                   : SIZE_MAX;
        }
        dq->local = local->lines_was != SIZE_MAX ? local : NULL;
    }
    dq->records = q->records;
    size_t page_total = 0;
    if (flow)
    {
        litryn_publishing_flow_view placed_flow;
        litryn_publishing_view placed_model;
        TRY(litryn_publishing_flow_get(flow, &placed_flow));
        TRY(litryn_publishing_get(placed_flow.publishing, &placed_model));
        page_total = placed_model.page_count;
        /* The display can only take placements the flow itself took. When a sizing
         * pass intervened, both flows must have taken the same prefix. The prior
         * splice is from the displayed generation (litryn_frame_plan_change).
         * Make no claim for a suffix through that intervening generation. */
        if (dq->local)
        {
            size_t prefix = placed_flow.placed_from;
            if (across.from)
            {
                litryn_publishing_flow_view prior = {0};
                if (previous_flow)
                {
                    TRY(litryn_publishing_flow_get(previous_flow, &prior));
                }
                if (prior.placed_from < prefix)
                {
                    prefix = prior.placed_from;
                }
            }
            if (placed_flow.realigned || !placed_flow.taken_paragraphs || prefix < local->paragraph)
            {
                local->plan_generation = 0;
            }
            else if (across.from || placed_flow.placed_end > local->paragraph + local->count)
            {
                local->count = selected.paragraph_count - local->paragraph;
            }
        }
    }
    else
    {
        litryn_pagination_view paged;
        TRY(litryn_pagination_get(pages, &paged));
        page_total = paged.page_count;
    }
    return litryn_text_display_signer_create(a, dq, flow, page_total, signer);
}
