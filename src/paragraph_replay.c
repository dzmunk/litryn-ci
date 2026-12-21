#include "paragraph_optimizer_internal.h"

#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* Lines [from, end)'s spacing against their plans. */
static litryn_result check_spacing(litryn_optimizer_builder *b, litryn_justification_reader *vr,
                                   size_t from, size_t end)
{
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    for (size_t i = from; i < end; ++i)
    {
        const litryn_justification_line actual_line = litryn_justification_line_at(vr, i);
        const litryn_justification_line *actual = &actual_line;
        const litryn_paragraph_optimizer_line *expected = &lines[i];
        b->report.interactive.fitting_verifications +=
            b->request->fitting && ((const bool *)b->result->fast_lines.data)[i];
        if (actual->natural_advance != expected->natural_advance ||
            actual->target_advance != expected->fitting_target ||
            actual->optical_left != expected->optical_left ||
            actual->optical_right != expected->optical_right ||
            actual->optically_fitted != expected->optically_fitted ||
            actual->optical_justify != expected->optical_justify ||
            actual->effective_natural_advance != expected->effective_natural_advance ||
            actual->total_stretch != expected->stretch ||
            actual->total_shrink != expected->shrink ||
            actual->effective_natural_advance - actual->natural_advance != expected->suppression ||
            (b->request->tracking_policy && actual->justified &&
             (actual->residual != expected->residual ||
              actual->applied_adjustment != actual->target_advance -
                                                expected->effective_natural_advance -
                                                expected->residual)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    return LITRYN_OK;
}

/* The next run [*from, *end) of lines a build checks against their plans, from paragraph *at on
 * (litryn_optimizer_build's checks): every line at once, or with a local edit taken the lines of
 * each run of paragraphs from the edited one that this build composed rather than restored. */
static bool checked_run(const litryn_optimizer_builder *b, bool local, size_t line_count,
                        size_t *at, size_t *from, size_t *end)
{
    if (!local)
    {
        *from = 0;
        *end = line_count;
        return (*at)++ == 0;
    }
    const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    const size_t first = b->request->local_paragraph;
    const size_t last = first + b->splice_paragraphs[0];
    size_t i = *at > first ? *at : first;
    while (i < last && i < b->result->paragraphs.length &&
           ps[i].mode == LITRYN_PARAGRAPH_REUSED_PLAN)
    {
        ++i;
    }
    if (i >= last || i >= b->result->paragraphs.length)
    {
        *at = last;
        return false;
    }
    *from = ps[i].first_line;
    while (i < last && i < b->result->paragraphs.length &&
           ps[i].mode != LITRYN_PARAGRAPH_REUSED_PLAN)
    {
        ++i;
    }
    *end = i < b->result->paragraphs.length ? ps[i].first_line : line_count;
    *at = i;
    return *end <= line_count && *from <= *end;
}

/* Turn the selected lines into the final composition. Each stage compares its
 * result with the values chosen by the search before the builder publishes it. */
litryn_result litryn_optimizer_replay(litryn_optimizer_builder *b)
{
    /* Each composed line names its origin as the selection set it. */
    const litryn_paragraph_optimizer_line *selected_lines = b->result->lines.data;
    if (b->result->lines.length != b->result->plan.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_line_plan plan = {.linebreak = b->request->linebreak,
                             .lines = b->result->plan.data,
                             .line_count = b->result->plan.length,
                             .origins = selected_lines ? &selected_lines[0].origin : NULL,
                             .origin_stride = sizeof(litryn_paragraph_optimizer_line)};
    TRY(litryn_optimizer_prepared_verify(b));
    litryn_line_compose_report composed;
    /* Paragraphs whose plan identity the story's retained composition holds are copied from it. */
    litryn_line_compose_request compose = b->composition;
    litryn_line_compose_reuse earlier;
    TRY(litryn_optimizer_reuse_composition(b, &earlier));
    compose.reuse = earlier.previous ? &earlier : NULL;
    compose.stamp = litryn_optimizer_reuse_stamp(b);
    /* The search measured this story at this measure: the composition reuses that engine. */
    compose.engine = litryn_compose_evaluator_flow(b->evaluator, compose.max_inline_advance);
    /* The plan lines of the paragraphs the composition reads them for. */
    litryn_line_plan read = plan;
    if (compose.reuse && earlier.plan_to)
    {
        const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
        const size_t n = b->result->paragraphs.length;
        const size_t first =
            earlier.plan_from < n ? ps[earlier.plan_from].first_line : plan.line_count;
        const size_t past = earlier.plan_to < n ? ps[earlier.plan_to].first_line : plan.line_count;
        if (first > past || past > plan.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        read.lines += first;
        read.line_count = past - first;
        read.origins = plan.origins ? &selected_lines[first].origin : NULL;
    }
    const litryn_result built = litryn_line_compose_build_plan(litryn_optimizer_reuse_allocator(b),
                                                               &compose, &read, &composed);
    TRY(built);
    if (compose.reuse && b->request->reuse_verify && composed.work.copied_paragraphs &&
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
    /* Paragraphs composed and the runs the composition checked and took. */
    b->report.counted.made += composed.work.paragraphs - composed.work.copied_paragraphs;
    b->report.counted.walked += earlier.take_count;
    /* The searches: edges composed, states taken from kept searches and lines set from the plans
     * of taken selections, and kept records compared with this composition's inputs. */
    b->report.counted.made += b->report.work.edges;
    b->report.counted.copied +=
        b->report.interactive.resumed_states + b->report.interactive.taken_lines;
    b->report.counted.compared += b->report.interactive.resume_compared;
    if (composed.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.composition = composed.outcome;
        b->report.reconstruction = composed.reconstruction;
        b->report.discretionary = composed.discretionary;
        return LITRYN_OK;
    }
    b->result->composition = composed.result;
    /* Paragraphs whose composition was copied keep the held justification's segments: with the
     * store's allocator, since the store keeps this one's in turn. */
    litryn_justification_request q = litryn_optimizer_spacing_request(b, composed.result);
    litryn_justification_reuse kept_spacing;
    litryn_optimizer_reuse_justification(b, &kept_spacing);
    q.reuse = kept_spacing.takes ? &kept_spacing : NULL;
    q.keep = b->request->reuse != NULL;
    /* Each line's glyph scaling takes its scored share before word spacing. */
    const size_t scaled_lines =
        b->request->expansion_policy ? b->result->expansion_lines.length : 0;
    litryn_layout_unit *scaled_first = NULL;
    litryn_result spaced = LITRYN_OK;
    if (scaled_lines)
    {
        void *memory = NULL;
        spaced =
            scaled_lines > SIZE_MAX / sizeof(litryn_layout_unit)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(b->result->allocator, scaled_lines * sizeof(litryn_layout_unit),
                                  _Alignof(litryn_layout_unit), &memory);
        scaled_first = memory;
    }
    if (spaced == LITRYN_OK && scaled_first)
    {
        const litryn_paragraph_expansion_line *scored = b->result->expansion_lines.data;
        for (size_t i = 0; i < scaled_lines; ++i)
        {
            scaled_first[i] = scored[i].applied;
        }
        q.scaled_first = scaled_first;
        q.scaled_first_count = scaled_lines;
    }
    litryn_justification_report justified = {0};
    if (spaced == LITRYN_OK)
    {
        spaced = litryn_justification_build(litryn_optimizer_reuse_allocator(b), &q, &justified);
    }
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
    if (scaled_first)
    {
        litryn_deallocate(b->result->allocator, scaled_first,
                          scaled_lines * sizeof(litryn_layout_unit), _Alignof(litryn_layout_unit));
    }
    TRY(spaced);
    b->report.kept_spacing_lines = justified.outcome == LITRYN_JUSTIFICATION_READY && q.reuse
                                       ? litryn_justification_kept_lines(justified.result)
                                       : 0;
    if (justified.outcome != LITRYN_JUSTIFICATION_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.spacing = justified.outcome;
        return LITRYN_OK;
    }
    b->result->justification = justified.result;
    litryn_justification_view v;
    TRY(litryn_justification_get(justified.result, &v));
    litryn_justification_reader vr = {.view = &v};
    if (v.line_count != b->result->lines.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    /* Each line's composition, spacing, scaling and final advance against its plan: with a local
     * edit, the lines of the paragraphs from the edited one on that this build composed, every
     * other line being restored from a plan whose build checked it, its records kept or made
     * again from equal inputs (all under verify). */
    const bool local = b->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && !b->request->reuse_verify;
    size_t checked_from = 0;
    size_t checked_end = 0;
    if (local && b->splice_lines[1] > v.line_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t at = 0; checked_run(b, local, v.line_count, &at, &checked_from, &checked_end);)
    {
        litryn_line_compose_view physical = {0};
        if (b->request->flow)
        {
            TRY(litryn_line_compose_get(composed.result, &physical));
            if (checked_end > physical.line_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t i = checked_from; b->request->flow && i < checked_end; ++i)
        {
            litryn_paragraph_vertical vertical = {0};
            TRY(b->request->flow->vertical(b->request->flow->vertical_user, &physical, i,
                                           &vertical));
            if (vertical.above != lines[i].flow.above || vertical.below != lines[i].flow.below)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        TRY(check_spacing(b, &vr, checked_from, checked_end));
        /* Only the lines this build searched are read (restore marks the kept ones). */
        TRY(litryn_optimizer_fast_verify(b, &v, checked_from, checked_end));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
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
        b->report.kept_expansion_lines = eq.reuse ? litryn_font_expansion_kept_lines(er.result) : 0;
        litryn_font_expansion_view ev;
        TRY(litryn_font_expansion_get(er.result, &ev));
        litryn_font_expansion_reader er_lines = {.view = &ev};
        const litryn_paragraph_expansion_line *expected = b->result->expansion_lines.data;
        if (ev.line_count != v.line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t at = 0, i = 0;
             b->request->expansion_policy &&
             checked_run(b, local, v.line_count, &at, &checked_from, &checked_end);)
        {
            TRY(litryn_optimizer_expansion_verify(b, &ev, checked_from, checked_end));
            for (i = checked_from; i < checked_end; ++i)
            {
                const litryn_font_expansion_line line = litryn_font_expansion_line_at(&er_lines, i);
                const litryn_font_expansion_line *a = &line;
                if (a->total_stretch != expected[i].stretch ||
                    a->total_shrink != expected[i].shrink ||
                    a->applied_expansion != expected[i].applied ||
                    a->residual != expected[i].post_residual)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                const litryn_justification_line vi = litryn_justification_line_at(&vr, i);
                if (vi.justified && (vi.residual != lines[i].residual ||
                                     vi.applied_adjustment !=
                                         vi.target_advance - lines[i].effective_natural_advance -
                                             lines[i].residual))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
    }
    if (b->request->tracking_policy)
    {
        litryn_tracking_request tq = {.expansion = b->result->expansion,
                                      .policy = b->request->tracking_policy,
                                      .policy_user = b->request->tracking_user};
        litryn_tracking_report tr;
        TRY(litryn_tracking_build(b->result->allocator, &tq, &tr));
        if (!tr.result)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->result->tracking = tr.result;
        b->report.interactive.final_tracking_policy_calls = tr.work.policy_calls;
        litryn_tracking_view tv;
        TRY(litryn_tracking_get(tr.result, &tv));
        const litryn_paragraph_tracking_line *expected = b->result->tracking_lines.data;
        for (size_t i = 0; i < tv.line_count; ++i)
        {
            const litryn_tracking_line a_read = litryn_tracking_line_at(&tv, i);
            const litryn_tracking_line *a = &a_read;
            if (a->total_stretch != expected[i].stretch || a->total_shrink != expected[i].shrink ||
                a->applied_tracking != expected[i].applied ||
                a->residual != expected[i].post_residual)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        TRY(litryn_optimizer_tracking_verify(b, &tv));
    }
    b->report.work.replay_lines = v.line_count;
    if (b->interactive)
    {
        litryn_paragraph_interactive_work *w = &b->report.interactive;
        w->paragraphs = b->report.work.paragraphs;
        w->candidates = b->report.work.candidates;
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
    {
        litryn_tracking_view tracking = {0};
        litryn_font_expansion_view expansion = {0};
        if (b->result->tracking)
        {
            TRY(litryn_tracking_get(b->result->tracking, &tracking));
            if (tracking.line_count != v.line_count ||
                (v.line_count && !tracking.records && !tracking.untracked))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (b->result->expansion)
        {
            TRY(litryn_font_expansion_get(b->result->expansion, &expansion));
            if (expansion.line_count != v.line_count || (v.line_count && !expansion.segments))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_font_expansion_reader expansion_reader = {.view = &expansion};
        for (size_t at = 0, i = 0;
             checked_run(b, local, v.line_count, &at, &checked_from, &checked_end);)
        {
            for (i = checked_from; i < checked_end; ++i)
            {
                const litryn_justification_line vi = litryn_justification_line_at(&vr, i);
                litryn_layout_unit actual =
                    tracking.expansion ? litryn_tracking_line_at(&tracking, i).final_advance
                    : expansion.segments
                        ? litryn_font_expansion_line_at(&expansion_reader, i).final_advance
                        : vi.final_advance;
                litryn_layout_unit target = vi.target_advance;
                litryn_u64 overflow = actual > target ? (litryn_u64)(actual - target) : 0;
                if (actual != lines[i].final_advance || overflow != lines[i].overflow)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
    }
    b->report.paragraph = b->report.line_start = b->report.boundary = SIZE_MAX;
    b->report.composition = LITRYN_LINE_COMPOSE_READY;
    b->report.reconstruction = LITRYN_LINE_RECONSTRUCT_READY;
    b->report.discretionary = LITRYN_LINE_DISCRETIONARY_READY;
    b->report.spacing = LITRYN_JUSTIFICATION_READY;
    return LITRYN_OK;
}
