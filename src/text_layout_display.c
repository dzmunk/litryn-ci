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
static litryn_text_display_plan plan_at(const void *user, size_t index)
{
    const litryn_paragraph_optimizer_paragraph *ps = user;
    const litryn_paragraph_optimizer_paragraph *p = &ps[index];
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
        const litryn_paragraph_optimizer_paragraph *p = &selected->paragraphs[i];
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
    bool has_notes, litryn_u64 plan_was, litryn_paragraph_reuse_splice across,
    litryn_text_display_local *local, litryn_text_display_request *dq,
    litryn_text_display_signer **signer)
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
    dq->plan_user = selected.paragraphs;
    dq->paragraph_identity_count = selected.paragraph_count;
    dq->previous = q->previous;
    dq->plan_generation = litryn_paragraph_reuse_generation(q->reuse);
    /* A page holding notes' bodies is matched by its records: a body's logical place
     * moves with the edit while its source stands. */
    if (q->local_edit && optimized->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && plan_was &&
        !has_notes)
    {
        *local = (litryn_text_display_local){.paragraph = q->local_paragraph,
                                             .count = optimized->splice_count,
                                             .lines = optimized->splice_lines,
                                             .lines_was = optimized->splice_lines_was,
                                             .edited = q->local_count,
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
    }
    else
    {
        litryn_pagination_view paged;
        TRY(litryn_pagination_get(pages, &paged));
        page_total = paged.page_count;
    }
    return litryn_text_display_signer_create(a, dq, flow, page_total, signer);
}
