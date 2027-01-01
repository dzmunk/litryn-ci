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
            if (vertical.above != planned->flow.above || vertical.below != planned->flow.below ||
                vertical.ascent != planned->flow.ascent ||
                vertical.leading != planned->flow.leading)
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
            (expansion->set && line.justified &&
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

/* Which stages after spacing the lines are given (stages_stand). */
static bool scales(const litryn_optimizer_builder *b)
{
    return b->request->expansion_policy || b->request->tracking_policy || b->request->protrude;
}

static bool tracks(const litryn_optimizer_builder *b)
{
    return b->request->tracking_policy || b->request->protrude;
}

static litryn_result replay_spacing(litryn_optimizer_builder *b,
                                    const litryn_line_compose_result *composition, size_t lines,
                                    bool compare, litryn_justification_view *out)
{
    litryn_justification_request q = litryn_optimizer_spacing_request(b, composition);
    q.keep = b->request->reuse != NULL;
    if (b->request->expansion_policy)
    {
        q.scaled_first = scaled_first;
        q.scaled_user = b->result;
    }
    litryn_justification_report made = {0};
    TRY(litryn_justification_build(litryn_optimizer_reuse_allocator(b), &q, &made));
    b->result->justification = made.result;
    b->report.counted.made += made.work.lines;
    if (made.outcome != LITRYN_JUSTIFICATION_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.spacing = made.outcome;
        return LITRYN_OK;
    }
    if (compare)
    {
        q.keep = false;
        litryn_justification_report fresh = {0};
        TRY(litryn_justification_build(b->result->allocator, &q, &fresh));
        const bool equal = fresh.result && litryn_justification_equal(fresh.result, made.result);
        litryn_justification_destroy(fresh.result);
        TRY(equal ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    TRY(litryn_justification_get(made.result, out));
    return out->line_count == lines ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result replay_expansion(litryn_optimizer_builder *b, size_t lines, bool compare,
                                      litryn_font_expansion_view *out)
{
    litryn_font_expansion_request q = {.justification = b->result->justification,
                                       .policy = b->request->expansion_policy,
                                       .policy_user = b->request->expansion_user,
                                       .keep = b->request->reuse != NULL};
    litryn_font_expansion_report made;
    TRY(litryn_font_expansion_build(litryn_optimizer_reuse_allocator(b), &q, &made));
    b->result->expansion = made.result;
    b->report.counted.made += made.work.lines;
    if (compare)
    {
        q.keep = false;
        litryn_font_expansion_report fresh = {0};
        TRY(litryn_font_expansion_build(b->result->allocator, &q, &fresh));
        const bool equal =
            fresh.result && made.result && litryn_font_expansion_equal(fresh.result, made.result);
        litryn_font_expansion_destroy(fresh.result);
        TRY(equal ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    TRY(litryn_font_expansion_get(made.result, out));
    return out->line_count == lines ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result replay_tracking(litryn_optimizer_builder *b, size_t lines, bool compare,
                                     litryn_tracking_view *out)
{
    litryn_tracking_request q = {.expansion = b->result->expansion,
                                 .policy = b->request->tracking_policy,
                                 .policy_user = b->request->tracking_user,
                                 .keep = b->request->reuse != NULL};
    litryn_tracking_report made;
    TRY(litryn_tracking_build(litryn_optimizer_reuse_allocator(b), &q, &made));
    b->result->tracking = made.result;
    b->report.counted.made += made.work.lines;
    b->report.interactive.final_tracking_policy_calls += made.work.policy_calls;
    if (compare)
    {
        q.keep = false;
        litryn_tracking_report fresh = {0};
        TRY(litryn_tracking_build(b->result->allocator, &q, &fresh));
        const bool equal =
            fresh.result && made.result && litryn_tracking_equal(fresh.result, made.result);
        litryn_tracking_destroy(fresh.result);
        TRY(equal ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    TRY(litryn_tracking_get(made.result, out));
    return out->line_count == lines ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result replay_protrusion(litryn_optimizer_builder *b, bool compare)
{
    litryn_margin_protrusion_request q = {.tracking = b->result->tracking,
                                          .policy = b->request->protrusion_policy,
                                          .policy_user = b->request->protrusion_user,
                                          .keep = b->request->reuse != NULL};
    litryn_margin_protrusion_report made;
    TRY(litryn_margin_protrusion_build(litryn_optimizer_reuse_allocator(b), &q, &made));
    b->result->protrusion = made.result;
    b->report.protrusion_lines += made.work.lines;
    if (compare)
    {
        q.keep = false;
        litryn_margin_protrusion_report fresh = {0};
        TRY(litryn_margin_protrusion_build(b->result->allocator, &q, &fresh));
        const bool equal = fresh.result && made.result &&
                           litryn_margin_protrusion_equal(fresh.result, made.result);
        litryn_margin_protrusion_destroy(fresh.result);
        TRY(equal ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT);
    }
    return made.result ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Composes the plan's lines and makes what its stages say of them, in place of what the result has
 * of an earlier part of them. Of the whole plan the lines taken are compared, when they are to be.
 */
static litryn_result replay_lines(litryn_optimizer_builder *b,
                                  const litryn_line_compose_request *compose,
                                  const litryn_line_plan *plan, litryn_justification_view *spacing,
                                  litryn_font_expansion_view *expansion,
                                  litryn_tracking_view *tracking)
{
    litryn_line_compose_report composed;
    TRY(litryn_line_compose_build_plan(litryn_optimizer_reuse_allocator(b), compose, plan,
                                       &composed));
    const bool compare = compose->reuse && b->request->reuse_verify && !plan->paragraph_count;
    if (compare && composed.work.copied_lines && composed.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        /* The oracle: the same plan composed afresh holds equal records. */
        litryn_line_compose_request fresh = *compose;
        fresh.reuse = NULL;
        litryn_line_compose_report cold = {0};
        litryn_result checked =
            litryn_line_compose_build_plan(b->result->allocator, &fresh, plan, &cold);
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
    if (composed.outcome != LITRYN_LINE_COMPOSE_READY)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_REPLAY_REFUSED;
        b->report.composition = composed.outcome;
        b->report.reconstruction = composed.reconstruction;
        b->report.discretionary = composed.discretionary;
        return LITRYN_OK;
    }
    litryn_paragraph_optimizer_result *r = b->result;
    litryn_margin_protrusion_destroy(r->protrusion);
    litryn_tracking_destroy(r->tracking);
    litryn_font_expansion_destroy(r->expansion);
    litryn_justification_destroy(r->justification);
    litryn_line_compose_destroy(r->composition);
    r->protrusion = NULL;
    r->tracking = NULL;
    r->expansion = NULL;
    r->justification = NULL;
    r->composition = composed.result;
    const size_t lines = plan->line_count;
    TRY(replay_spacing(b, composed.result, lines, compare, spacing));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    TRY(scales(b) ? replay_expansion(b, lines, compare, expansion) : LITRYN_OK);
    TRY(tracks(b) ? replay_tracking(b, lines, compare, tracking) : LITRYN_OK);
    return b->request->protrude ? replay_protrusion(b, compare) : LITRYN_OK;
}

/* Where the part of the plan ends that begins at line `from`: with the paragraph that so many lines
 * more reach into. */
static size_t part_end(const litryn_optimizer_builder *b, size_t from)
{
    enum
    {
        LINES = 1024
    };

    const size_t count = b->result->line_count;
    if (count - from <= LINES)
    {
        return count;
    }
    size_t end = from + LINES;
    const size_t paragraph = read_selection(b->result, end - 1).line.paragraph;
    while (end < count && read_selection(b->result, end).line.paragraph == paragraph)
    {
        ++end;
    }
    return end;
}

litryn_result litryn_optimizer_replay(litryn_optimizer_builder *b)
{
    /* Each composed line names its origin as the selection set it. */
    litryn_line_plan plan = {.typesetting = b->request->typesetting,
                             .line_count = b->result->line_count,
                             .read = read_selection,
                             .user = b->result};
    /* Paragraphs whose plan identity the store's composition holds are taken from it. */
    litryn_line_compose_request compose = b->composition;
    litryn_line_compose_reuse earlier;
    TRY(litryn_optimizer_reuse_composition(b, &earlier));
    compose.reuse = earlier.previous ? &earlier : NULL;
    /* The search measured this story at this measure: the composition reuses that engine. */
    compose.engine = litryn_compose_evaluator_flow(b->evaluator, compose.max_inline_advance);
    litryn_justification_view v;
    litryn_font_expansion_view expansion = {0};
    litryn_tracking_view tracking = {0};
    /* Where all are composed and kept, they are composed in parts, each taking those before it:
     * what a composition holds until its records are packed is then a part's, not the text's. */
    const bool parts = b->request->reuse && !earlier.previous;
    litryn_line_compose_take before = {.held = true};
    for (size_t end = parts ? part_end(b, 0) : plan.line_count; end < plan.line_count;
         end = part_end(b, end))
    {
        litryn_line_plan part = plan;
        part.line_count = end;
        part.paragraph_count = read_selection(b->result, end - 1).line.paragraph + 1;
        TRY(replay_lines(b, &compose, &part, &v, &expansion, &tracking));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        before.count = part.paragraph_count;
        before.lines = end;
        earlier = (litryn_line_compose_reuse){
            .previous = b->result->composition, .takes = &before, .take_count = 1};
        compose.reuse = &earlier;
    }
    compose.stamp = litryn_optimizer_reuse_stamp(b);
    earlier.verify = b->request->reuse_verify;
    TRY(replay_lines(b, &compose, &plan, &v, &expansion, &tracking));
    if (parts)
    {
        /* What its own parts took is none of the store's. */
        b->report.copied_paragraphs = 0;
        b->report.copied_lines = 0;
    }
    /* The searches: edges composed, states taken from kept searches, and kept records compared
     * with this composition's inputs. */
    b->report.counted.made += b->report.work.edges;
    b->report.counted.copied += b->report.interactive.resumed_states;
    b->report.counted.compared += b->report.interactive.resume_compared;
    b->report.counted.walked += litryn_compose_evaluator_spaced(b->evaluator);
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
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
