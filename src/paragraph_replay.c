#include "paragraph_optimizer_internal.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* The selected scores live through both the replay and its cold check. Justification
 * only asks for a line when distributing that line's space. */
static litryn_layout_unit scaled_first(void *user, size_t line)
{
    const litryn_paragraph_optimizer_result *r = user;
    return line < r->line_count ? litryn_paragraph_optimizer_expansion_at(r, line).applied : 0;
}

/* Ordinary policy supplies each replay record. The verification pass compares the selected
 * plan with those records, including the individual opportunities an intrinsic certified. */
static litryn_result verify_replay(litryn_optimizer_builder *b, const litryn_justification_view *v,
                                   const litryn_font_expansion_view *expansion,
                                   const litryn_tracking_view *tracking)
{
    litryn_line_compose_view physical;
    TRY(litryn_line_compose_get(b->result->composition, &physical));
    if (v->line_count != physical.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_justification_reader vr = {.view = v};
    litryn_font_expansion_reader er = {.view = expansion};
    litryn_tracking_reader tr = {.view = tracking};
    for (size_t i = 0; i < v->line_count; ++i)
    {
        litryn_paragraph_optimizer_line scratch;
        const litryn_paragraph_optimizer_line *planned =
            litryn_optimizer_read_line(b->result, i, &scratch);
        if (b->request->flow)
        {
            litryn_paragraph_vertical vertical = {0};
            TRY(b->request->flow->vertical(b->request->flow->vertical_user, &physical, i,
                                           &vertical));
            if (vertical.above != planned->flow.above || vertical.below != planned->flow.below)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        const litryn_justification_line line = litryn_justification_line_at(&vr, i);
        b->report.interactive.fitting_verifications +=
            b->request->fitting && planned->fast_selection;
        if (line.natural_advance != planned->natural_advance ||
            line.target_advance != planned->fitting_target ||
            line.optical_left != planned->optical_left ||
            line.optical_right != planned->optical_right ||
            line.optically_fitted != planned->optically_fitted ||
            line.optical_justify != planned->optical_justify ||
            line.effective_natural_advance != planned->effective_natural_advance ||
            line.total_stretch != planned->stretch || line.total_shrink != planned->shrink ||
            line.effective_natural_advance - line.natural_advance != planned->suppression ||
            (expansion->directory && line.justified &&
             (line.residual != planned->residual ||
              line.applied_adjustment !=
                  line.target_advance - planned->effective_natural_advance - planned->residual)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_layout_unit advance = line.final_advance;
        if (b->request->expansion_policy)
        {
            const litryn_font_expansion_line scaled = litryn_font_expansion_line_at(&er, i);
            const litryn_paragraph_expansion_line expected =
                litryn_paragraph_optimizer_expansion_at(b->result, i);
            if (scaled.total_stretch != expected.stretch ||
                scaled.total_shrink != expected.shrink ||
                scaled.applied_expansion != expected.applied ||
                scaled.residual != expected.post_residual)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            advance = scaled.final_advance;
        }
        if (b->request->tracking_policy)
        {
            const litryn_tracking_line tracked = litryn_tracking_line_at(&tr, i);
            const litryn_paragraph_tracking_line expected =
                litryn_paragraph_optimizer_tracking_at(b->result, i);
            if (tracked.total_stretch != expected.stretch ||
                tracked.total_shrink != expected.shrink ||
                tracked.applied_tracking != expected.applied ||
                tracked.residual != expected.post_residual)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            advance = tracked.final_advance;
        }
        const litryn_u64 overflow =
            advance > line.target_advance ? (litryn_u64)(advance - line.target_advance) : 0;
        if (advance != planned->final_advance || overflow != planned->overflow)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return litryn_optimizer_fast_verify(b, &physical, v, expansion, tracking);
}

static litryn_line_selection read_selection(const void *user, size_t i)
{
    litryn_paragraph_optimizer_line scratch;
    const litryn_paragraph_optimizer_line *l = litryn_optimizer_read_line(user, i, &scratch);
    return (litryn_line_selection){.line = l->selected, .origin = l->origin};
}

/* Turn the selected lines into the final composition. */
litryn_result litryn_optimizer_replay(litryn_optimizer_builder *b)
{
    /* Each composed line names its origin as the selection set it. */
    litryn_line_plan plan = {.typesetting = b->request->typesetting,
                             .line_count = b->result->line_count,
                             .read = read_selection,
                             .user = b->result};
    TRY(litryn_optimizer_prepared_verify(b));
    litryn_line_compose_report composed;
    /* Paragraphs whose plan identity the store's composition holds are taken from it. */
    litryn_line_compose_request compose = b->composition;
    litryn_line_compose_reuse earlier;
    TRY(litryn_optimizer_reuse_composition(b, &earlier));
    compose.reuse = earlier.previous ? &earlier : NULL;
    compose.stamp = litryn_optimizer_reuse_stamp(b);
    /* The search measured this story at this measure: the composition reuses that engine. */
    compose.engine = litryn_compose_evaluator_flow(b->evaluator, compose.max_inline_advance);
    const litryn_result built = litryn_line_compose_build_plan(litryn_optimizer_reuse_allocator(b),
                                                               &compose, &plan, &composed);
    TRY(built);
    if (compose.reuse && b->request->reuse_verify && composed.work.copied_lines &&
        composed.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        /* The oracle: the same plan composed afresh holds equal records. */
        litryn_line_compose_request fresh = compose;
        fresh.reuse = NULL;
        litryn_line_compose_report cold = {0};
        litryn_result checked =
            litryn_line_compose_build_plan(b->result->allocator, &fresh, &plan, &cold);
        if (checked == LITRYN_OK && (cold.outcome != LITRYN_LINE_COMPOSE_READY ||
                                     !litryn_line_compose_equal(cold.result, composed.result)))
        {
            checked = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_line_compose_destroy(cold.result);
        if (checked != LITRYN_OK)
        {
            litryn_line_compose_destroy(composed.result);
            return checked;
        }
    }
    b->report.copied_paragraphs = composed.work.copied_paragraphs;
    b->report.copied_lines = composed.work.copied_lines;
    /* Paragraphs and lines composed, and the runs of lines the composition took. */
    b->report.counted.made += composed.work.paragraphs - composed.work.copied_paragraphs +
                              composed.work.lines - composed.work.copied_lines;
    b->report.counted.walked += composed.work.copied_runs;
    /* The searches: edges composed, states taken from kept searches and lines set from the plans
     * of taken selections, and kept records compared with this composition's inputs. */
    b->report.counted.made += b->report.work.edges;
    b->report.counted.copied +=
        b->report.interactive.resumed_states + b->report.interactive.taken_lines;
    b->report.counted.compared += b->report.interactive.resume_compared;
    b->report.counted.walked += litryn_compose_evaluator_spaced(b->evaluator);
    if (composed.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.composition = composed.outcome;
        b->report.reconstruction = composed.reconstruction;
        b->report.discretionary = composed.discretionary;
        return LITRYN_OK;
    }
    b->result->composition = composed.result;
    /* The lines the composition takes are the held justification's: with the store's allocator,
     * since the store keeps this one's in turn. */
    litryn_justification_request q = litryn_optimizer_spacing_request(b, composed.result);
    litryn_justification_reuse kept_spacing;
    litryn_optimizer_reuse_justification(b, &kept_spacing);
    q.reuse = kept_spacing.takes ? &kept_spacing : NULL;
    q.keep = b->request->reuse != NULL;
    if (b->request->expansion_policy)
    {
        q.scaled_first = scaled_first;
        q.scaled_user = b->result;
    }
    litryn_justification_report justified = {0};
    litryn_result spaced =
        litryn_justification_build(litryn_optimizer_reuse_allocator(b), &q, &justified);
    if (spaced == LITRYN_OK && q.reuse && b->request->reuse_verify &&
        justified.outcome == LITRYN_JUSTIFICATION_READY)
    {
        /* The oracle: the same request justified afresh holds equal records. */
        litryn_justification_request fresh = q;
        fresh.reuse = NULL;
        fresh.keep = false;
        litryn_justification_report cold = {0};
        spaced = litryn_justification_build(b->result->allocator, &fresh, &cold);
        if (spaced == LITRYN_OK && (cold.outcome != LITRYN_JUSTIFICATION_READY ||
                                    !litryn_justification_equal(cold.result, justified.result)))
        {
            spaced = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_justification_destroy(cold.result);
        if (spaced != LITRYN_OK)
        {
            litryn_justification_destroy(justified.result);
        }
    }
    TRY(spaced);
    b->report.kept_spacing_ranges = justified.work.kept_ranges;
    b->report.kept_spacing_lines = justified.work.kept_lines;
    b->report.counted.made += justified.work.lines;
    if (justified.outcome != LITRYN_JUSTIFICATION_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.spacing = justified.outcome;
        return LITRYN_OK;
    }
    b->result->justification = justified.result;
    litryn_justification_view v;
    TRY(litryn_justification_get(justified.result, &v));
    if (v.line_count != b->result->line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_font_expansion_view expansion = {0};
    litryn_tracking_view tracking = {0};
    if (b->request->expansion_policy || b->request->tracking_policy)
    {
        litryn_font_expansion_request eq = {.justification = justified.result,
                                            .policy = b->request->expansion_policy,
                                            .policy_user = b->request->expansion_user,
                                            .keep = b->request->reuse != NULL};
        litryn_font_expansion_reuse kept_expansion;
        litryn_optimizer_reuse_expansion(b, &kept_expansion);
        eq.reuse = kept_expansion.takes ? &kept_expansion : NULL;
        litryn_font_expansion_report er;
        litryn_result expanded =
            litryn_font_expansion_build(litryn_optimizer_reuse_allocator(b), &eq, &er);
        if (expanded == LITRYN_OK && eq.reuse && b->request->reuse_verify && er.result)
        {
            /* The oracle: the same request expanded afresh holds equal records. */
            litryn_font_expansion_request fresh = eq;
            fresh.reuse = NULL;
            fresh.keep = false;
            litryn_font_expansion_report cold = {0};
            expanded = litryn_font_expansion_build(b->result->allocator, &fresh, &cold);
            if (expanded == LITRYN_OK &&
                (!cold.result || !litryn_font_expansion_equal(cold.result, er.result)))
            {
                expanded = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_font_expansion_destroy(cold.result);
            if (expanded != LITRYN_OK)
            {
                litryn_font_expansion_destroy(er.result);
            }
        }
        TRY(expanded);
        if (!er.result)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->result->expansion = er.result;
        b->report.kept_expansion_ranges = er.work.kept_ranges;
        b->report.kept_expansion_lines = er.work.kept_lines;
        b->report.counted.made += er.work.lines;
        TRY(litryn_font_expansion_get(er.result, &expansion));
        if (expansion.line_count != v.line_count || (v.line_count && !expansion.directory))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (b->request->tracking_policy)
    {
        litryn_tracking_request tq = {.expansion = b->result->expansion,
                                      .policy = b->request->tracking_policy,
                                      .policy_user = b->request->tracking_user,
                                      .keep = b->request->reuse != NULL};
        litryn_tracking_reuse kept_tracking;
        litryn_optimizer_reuse_tracking(b, &kept_tracking);
        tq.reuse = kept_tracking.takes ? &kept_tracking : NULL;
        litryn_tracking_report tr;
        litryn_result tracked =
            litryn_tracking_build(litryn_optimizer_reuse_allocator(b), &tq, &tr);
        if (tracked == LITRYN_OK && tq.reuse && b->request->reuse_verify && tr.result)
        {
            /* The oracle: the same request tracked afresh holds equal records. */
            litryn_tracking_request fresh = tq;
            fresh.reuse = NULL;
            fresh.keep = false;
            litryn_tracking_report cold = {0};
            tracked = litryn_tracking_build(b->result->allocator, &fresh, &cold);
            if (tracked == LITRYN_OK &&
                (!cold.result || !litryn_tracking_equal(cold.result, tr.result)))
            {
                tracked = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_tracking_destroy(cold.result);
            if (tracked != LITRYN_OK)
            {
                litryn_tracking_destroy(tr.result);
            }
        }
        TRY(tracked);
        if (!tr.result)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->result->tracking = tr.result;
        b->report.kept_tracking_ranges = tr.work.kept_ranges;
        b->report.kept_tracking_lines = tr.work.kept_lines;
        b->report.counted.made += tr.work.lines;
        b->report.interactive.final_tracking_policy_calls = tr.work.policy_calls;
        TRY(litryn_tracking_get(tr.result, &tracking));
        if (tracking.line_count != v.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (b->request->reuse_verify)
    {
        TRY(verify_replay(b, &v, &expansion, &tracking));
    }
    b->report.work.replay_lines = v.line_count;
    if (b->interactive)
    {
        litryn_paragraph_interactive_work *w = &b->report.interactive;
        w->paragraphs = b->report.work.paragraphs;
        w->candidates = b->candidates->made;
        w->active_states = b->report.work.states;
        w->peak_active_states = b->report.work.peak_active_states;
        w->state_merges = b->report.work.merged_states;
        w->materializations = b->report.work.materialized_edges;
        w->replay_lines = v.line_count;
        if (!b->fast)
        {
            w->exact_edges = b->report.work.edges;
        }
    }
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    b->report.composition = LITRYN_LINE_COMPOSE_READY;
    b->report.reconstruction = LITRYN_LINE_RECONSTRUCT_READY;
    b->report.discretionary = LITRYN_LINE_DISCRETIONARY_READY;
    b->report.spacing = LITRYN_JUSTIFICATION_READY;
    return LITRYN_OK;
}
