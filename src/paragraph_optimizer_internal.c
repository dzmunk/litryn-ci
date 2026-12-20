#include "paragraph_optimizer_internal.h"
#include "font_expansion_internal.h"
#include "paragraph_score.h"
#include "tracking_internal.h"
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_evaluated evaluated;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

void litryn_optimizer_clear_states(builder *b)
{
    state *states = b->states.data;
    for (size_t i = 0; i < b->states.length; ++i)
    {
        litryn_compose_prefix_destroy(states[i].prefix);
    }
    litryn_vector_clear(&b->states);
}

bool litryn_optimizer_line_oriented(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *flow = b->request->flow;
    return flow ? litryn_paragraph_flow_line_oriented(flow, pi, b->request->line_oriented)
                : b->request->line_oriented;
}

/* Whether a cursor stands in the builder's window (builder.window). */
static bool litryn_optimizer_windowed(const builder *b, const litryn_optimizer_cursor *at)
{
    /* No row is open in a window: a line there meets no wrap. */
    return !at->row_next && at->region >= b->window_first &&
           (at->region < b->window_end ||
            (at->region == b->window_end && at->used < b->window_limit));
}

bool litryn_optimizer_tolerated(builder *b, const state *value)
{
    const litryn_paragraph_tolerance admitted =
        b->pass == LITRYN_OPTIMIZER_PASS_WITHIN    ? LITRYN_PARAGRAPH_WITHIN_TOLERANCE
        : b->pass == LITRYN_OPTIMIZER_PASS_WIDENED ? LITRYN_PARAGRAPH_WIDENED_TOLERANCE
                                                   : LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
    if (value->tolerance > admitted)
    {
        ++b->report.work.refused_edges;
        return false;
    }
    return true;
}

litryn_result litryn_optimizer_admit(builder *b, candidate *c, const state *value)
{
    state *states = b->states.data;
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        state *old = &states[i];
        /* Uniform-flow break selection has no line- or cursor-dependent future. */
        /* A drop cap's lines have their own measures: past them, line counts part no future. */
        const bool windowed =
            b->relaxed || (b->window && litryn_optimizer_windowed(b, &old->cursor) &&
                           litryn_optimizer_windowed(b, &value->cursor));
        const bool stable =
            (windowed || (b->has_stable_region && old->cursor.region >= b->stable_region &&
                          value->cursor.region >= b->stable_region)) &&
            old->lines >= b->cap_lines && value->lines >= b->cap_lines;
        const bool placed = b->request->flow && !b->forced_capture && !stable;
        /* Beside footnotes a window merges a state only into one strictly better before the
         * cursor is compared (litryn_optimizer_better), or at the same cursor: a suffix adds the
         * same to both there, but a carry can leave a cursor first in that order behind later. */
        const bool tied = windowed && !b->relaxed && b->request->flow->note_count &&
                          old->overflow == value->overflow && old->score == value->score &&
                          old->parts == value->parts && old->automatic == value->automatic &&
                          old->discretionaries == value->discretionaries &&
                          old->lines == value->lines &&
                          !litryn_optimizer_same_cursor(&old->cursor, &value->cursor);
        if (tied || old->fitness != value->fitness || old->discretionary != value->discretionary ||
            old->hyphens != value->hyphens ||
            ((b->request->line_measure_count || placed) && old->lines != value->lines) ||
            (placed && !litryn_optimizer_same_cursor(&old->cursor, &value->cursor)))
        {
            continue;
        }
        ++b->report.work.prefix_comparisons;
        if (!litryn_compose_prefix_equal(old->prefix, value->prefix))
        {
            continue;
        }
        ++b->report.work.merged_states;
        if (litryn_optimizer_better(b, value, old))
        {
            TRY(litryn_compose_prefix_retain(value->prefix));
            litryn_compose_prefix_destroy(old->prefix);
            *old = *value;
        }
        b->admitted = i;
        return LITRYN_OK;
    }
    TRY(litryn_compose_prefix_retain(value->prefix));
    litryn_result status = litryn_vector_append(&b->states, value, 1);
    if (status != LITRYN_OK)
    {
        litryn_compose_prefix_destroy(value->prefix);
        return status;
    }
    b->admitted = b->states.length - 1;
    ++c->state_count;
    ++b->report.work.states;
    if (b->states.length > b->report.work.peak_active_states)
    {
        b->report.work.peak_active_states = b->states.length;
    }
    return LITRYN_OK;
}

void litryn_optimizer_line_window_mark(const builder *b, candidate *c)
{
    if (!c->state_count)
    {
        return;
    }
    const state *states = b->states.data;
    size_t best = c->first_state;
    for (size_t i = c->first_state + 1; i < c->first_state + c->state_count; ++i)
    {
        best = litryn_optimizer_better(b, &states[i], &states[best]) ? i : best;
    }
    c->best_lines = states[best].lines;
}

void litryn_optimizer_line_window_cap(builder *b, candidate *c)
{
    if (c->state_count < 2)
    {
        return;
    }
    state *states = b->states.data;
    size_t best = c->first_state;
    for (size_t i = c->first_state + 1; i < c->first_state + c->state_count; ++i)
    {
        best = litryn_optimizer_better(b, &states[i], &states[best]) ? i : best;
    }
    const size_t lines = states[best].lines;
    size_t kept = c->first_state;
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        /* From the stable region on a line count parts no future, and such states merge. */
        const bool stable = b->has_stable_region && states[i].cursor.region >= b->stable_region;
        if (!stable && (!litryn_optimizer_line_window_open(states[i].lines, lines,
                                                           LITRYN_OPTIMIZER_PLACEMENT_LINES) ||
                        !litryn_optimizer_line_window_open(lines, states[i].lines,
                                                           LITRYN_OPTIMIZER_PLACEMENT_LINES)))
        {
            litryn_compose_prefix_destroy(states[i].prefix);
            ++b->report.interactive.line_window_dropped_states;
            continue;
        }
        states[kept++] = states[i];
    }
    b->states.length = kept;
    c->state_count = kept - c->first_state;
}

/* Later tie breaks compare predecessor state indices, so where a route may leave
 * some edges uninspected (width retirement, merged stable-measure states) a
 * destination's slots must not depend on which edge first reached them: every route puts them
 * in this order. Equal keys keep admission order; those differ only in a RIGHT patch value,
 * which only complete traversal reaches. */
/* A destination's state order: by fitness, discretionary last, hyphen run, line count, then
 * cursor; negative where a comes first. */
static int state_order(const state *p, const state *value)
{
    return p->fitness != value->fitness               ? (p->fitness < value->fitness ? -1 : 1)
           : p->discretionary != value->discretionary ? (value->discretionary ? -1 : 1)
           : p->hyphens != value->hyphens             ? (p->hyphens < value->hyphens ? -1 : 1)
           : p->lines != value->lines                 ? (p->lines < value->lines ? -1 : 1)
           : p->cursor.region != value->cursor.region
               ? (p->cursor.region < value->cursor.region ? -1 : 1)
           : p->cursor.used != value->cursor.used ? (p->cursor.used < value->cursor.used ? -1 : 1)
           : p->cursor.area != value->cursor.area ? (p->cursor.area < value->cursor.area ? -1 : 1)
           : p->cursor.pending != value->cursor.pending
               ? (p->cursor.pending < value->cursor.pending ? -1 : 1)
           : p->cursor.row_next != value->cursor.row_next
               ? (p->cursor.row_next < value->cursor.row_next ? -1 : 1)
               : 0;
}

void litryn_optimizer_order_states(builder *b, candidate *c)
{
    state *states = b->states.data;
    state *group = states + c->first_state;
    for (size_t i = 1; i < c->state_count; ++i)
    {
        const state value = group[i];
        size_t at = i;
        while (at > 0 && state_order(&group[at - 1], &value) > 0)
        {
            group[at] = group[at - 1];
            --at;
        }
        group[at] = value;
    }
}

/* The penalty of a break after the run holding logical byte `at`: its formula's (math_parse.h)
 * when it is the space between two pieces of inline maths, zero otherwise. */
static litryn_u32 math_penalty(const builder *b, size_t at)
{
    size_t lo = 0;
    size_t hi = b->text.run_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (b->text.runs[mid].logical_start <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_typesetting_run *r = lo ? &b->text.runs[lo - 1] : NULL;
    return r && r->math_gap && at - r->logical_start < r->logical_length ? r->math_penalty : 0;
}

static litryn_result collect(builder *b, size_t paragraph, size_t *automatic_at)
{
    litryn_vector_clear(&b->candidates);
    const litryn_linebreak_paragraph *p = &b->breaks.paragraphs[paragraph];
    size_t base = p->first_opportunity;
    size_t end = base + p->opportunity_count;
    size_t scalar = b->text.paragraphs[paragraph].first_scalar;
    /* The paragraph's automatic candidates, from *automatic_at on. */
    const litryn_hyphenation_paragraph *hp =
        paragraph < b->hyphens.paragraph_count ? &b->hyphens.paragraphs[paragraph] : NULL;
    const size_t hyphen_first = hp ? hp->first_candidate : 0;
    const size_t hyphen_end = hp ? hyphen_first + hp->candidate_count : 0;
    while (base < end || (*automatic_at >= hyphen_first && *automatic_at < hyphen_end))
    {
        litryn_hyphenation_candidate a_value = {0};
        const litryn_hyphenation_candidate *a = NULL;
        if (*automatic_at >= hyphen_first && *automatic_at < hyphen_end)
        {
            a_value = litryn_hyphenation_paragraph_candidate(hp, *automatic_at - hyphen_first);
            a = &a_value;
        }
        bool automatic = a && a->paragraph == paragraph &&
                         (base == end ||
                          a->logical_boundary <
                              litryn_linebreak_paragraph_opportunity(p, base - p->first_opportunity)
                                  .logical_boundary);
        candidate c = {0};
        c.line.paragraph = paragraph;
        if (automatic)
        {
            c.line.source = LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            c.line.source_index = (*automatic_at)++;
            c.line.word_start = a->word_start;
            c.line.word_length = a->word_length;
            c.line.visible_end = c.line.consumed_boundary = a->logical_boundary;
            c.line.end = LITRYN_LINEFLOW_SOFT_WRAP;
        }
        else
        {
            if (base == end || (a && a->paragraph == paragraph &&
                                a->logical_boundary == litryn_linebreak_paragraph_opportunity(
                                                           p, base - p->first_opportunity)
                                                           .logical_boundary))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_linebreak_opportunity o_value =
                litryn_linebreak_paragraph_opportunity(p, base - p->first_opportunity);
            const litryn_linebreak_opportunity *o = &o_value;
            c.line.source_index = base++;
            c.line.visible_end = o->separator_length ? o->separator_start : o->logical_boundary;
            c.line.consumed_boundary = o->logical_boundary;
            c.line.end = o->hard_break         ? LITRYN_LINEFLOW_HARD_BREAK
                         : o->separator_length ? LITRYN_LINEFLOW_UNICODE_FORCED_BREAK
                         : o->terminal         ? LITRYN_LINEFLOW_PARAGRAPH_END
                                               : LITRYN_LINEFLOW_SOFT_WRAP;
            c.mandatory = o->kind == LITRYN_LINEBREAK_MANDATORY;
            c.terminal = o->terminal;
            while (scalar < b->text.scalar_count &&
                   litryn_typesetting_scalar_at(&b->text, scalar).logical_start <
                       o->logical_boundary)
            {
                ++scalar;
            }
            const litryn_u32 before = scalar > b->text.paragraphs[paragraph].first_scalar
                                          ? litryn_typesetting_scalar_at(&b->text, scalar - 1).value
                                          : 0;
            c.authored = before == 0xad;
            c.hyphen_end = !c.mandatory && (before == 0x2d || before == 0x2010 || before == 0x2013);
            if (scalar > b->text.paragraphs[paragraph].first_scalar &&
                litryn_typesetting_scalar_at(&b->text, scalar - 1).kind ==
                    LITRYN_TEXT_ITEM_OBJECT &&
                !c.mandatory)
            {
                c.penalty = math_penalty(
                    b, litryn_typesetting_scalar_at(&b->text, scalar - 1).logical_start);
            }
        }
        TRY(litryn_vector_append(&b->candidates, &c, 1));
        ++b->report.work.candidates;
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_candidates(builder *b, size_t pi)
{
    if (b->candidates_ready)
    {
        return LITRYN_OK;
    }
    size_t at = b->hyphen_base;
    TRY(collect(b, pi, &at));
    b->candidates_ready = true;
    return at == b->hyphen_base + b->hyphen_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_optimizer_evaluate(builder *b, const candidate *c, size_t start,
                                        const litryn_compose_prefix *prefix, size_t line_ordinal,
                                        evaluated *out)
{
    litryn_layout_unit measure = 0;
    litryn_layout_unit following = 0;
    if (b->request->line_measure_count)
    {
        if (line_ordinal >= SIZE_MAX - b->paragraph_first_line)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const size_t at = b->paragraph_first_line + line_ordinal;
        measure = at < b->request->line_measure_count ? b->request->line_measures[at]
                                                      : b->request->max_inline_advance;
        following = at + 1 < b->request->line_measure_count ? b->request->line_measures[at + 1]
                                                            : b->request->max_inline_advance;
    }
    else if (b->paragraph_indent || b->first_indent || b->split_lanes || b->span_measure)
    {
        /* Only the line from the paragraph's start is its first (LANGUAGE §4). */
        measure = line_ordinal ? b->body_measure : b->first_measure;
        following = b->body_measure;
    }
    return litryn_optimizer_evaluate_measure(b, c, start, prefix, measure, following, line_ordinal,
                                             out);
}

litryn_result litryn_optimizer_evaluate_measure(builder *b, const candidate *c, size_t start,
                                                const litryn_compose_prefix *prefix,
                                                litryn_layout_unit measure,
                                                litryn_layout_unit following,
                                                size_t line_in_paragraph, evaluated *out)
{
    evaluated e = {0};
    litryn_line_plan_line line = c->line;
    line.logical_start = start;
    line.measure = measure;
    ++b->report.work.materialized_edges;
    if (b->interactive && b->request->tracking_policy)
    {
        ++b->report.interactive.tracking_exact_fallback_edges;
    }
    litryn_result status =
        litryn_compose_evaluate(b->evaluator, &line, prefix, following, &e.composed);
    if (status != LITRYN_OK)
    {
        return status;
    }
    b->report.work.reconstructions += e.composed.report.work.reconstructions;
    b->report.work.discretionaries += e.composed.report.work.discretionaries;
    b->report.composition = e.composed.report.outcome;
    b->report.reconstruction = e.composed.report.reconstruction;
    b->report.discretionary = e.composed.report.discretionary;
    if (e.composed.report.outcome == LITRYN_LINE_COMPOSE_READY)
    {
        litryn_justification_request q = {.policy = b->request->spacing_policy,
                                          .policy_user = b->request->spacing_user,
                                          .fitting = b->request->fitting,
                                          .fitting_user = b->request->fitting_user,
                                          .start_aligned = b->request->start_aligned,
                                          .justify_last = b->request->justify_last,
                                          .first_line_in_paragraph = line_in_paragraph};
        litryn_justification_report r;
        status = litryn_spacing_build_view(b->result->allocator, &q, &e.composed.view, &r);
        if (status == LITRYN_OK)
        {
            b->report.spacing = r.outcome;
            b->report.work.spacing_calls += r.work.policy_calls;
            litryn_justification_view v;
            if (r.outcome == LITRYN_JUSTIFICATION_READY)
            {
                status = litryn_justification_get(r.result, &v);
                if (status == LITRYN_OK && (v.line_count == 0 || v.line_count > 2))
                {
                    status = LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (status == LITRYN_OK)
                {
                    e.count = v.line_count;
                    e.usable = true;
                    /* Each line's glyph scaling and letter spacing capacities, totalled without
                     * building either: a candidate allocates nothing for them. */
                    for (size_t i = 0; i < e.count && i < 2; ++i)
                    {
                        e.facts[i] = v.lines[i];
                        e.lines[i] = litryn_line_compose_line_at(&e.composed.view, i);
                        if (b->request->expansion_policy)
                        {
                            litryn_font_expansion_line x = {0};
                            litryn_font_expansion_report analysis = {0};
                            status = litryn_font_expansion_visit_view(
                                &e.composed.view, &v, i, b->request->expansion_policy,
                                b->request->expansion_user, NULL, NULL, &x, &analysis);
                            if (b->interactive)
                            {
                                b->report.interactive.expansion_policy_calls +=
                                    analysis.work.policy_calls;
                            }
                            e.expansion[i].stretch = x.total_stretch;
                            e.expansion[i].shrink = x.total_shrink;
                            if (status != LITRYN_OK ||
                                analysis.outcome != LITRYN_FONT_EXPANSION_READY)
                            {
                                e.usable = false;
                                break;
                            }
                        }
                        if (b->request->tracking_policy)
                        {
                            litryn_tracking_request tq = {.policy = b->request->tracking_policy,
                                                          .policy_user = b->request->tracking_user};
                            litryn_tracking_report tr;
                            status = litryn_tracking_line_totals(&tq, &e.composed.view, &v, i,
                                                                 &e.tracking[i].stretch,
                                                                 &e.tracking[i].shrink, &tr);
                            if (status != LITRYN_OK || tr.outcome != LITRYN_TRACKING_READY)
                            {
                                e.usable = false;
                                break;
                            }
                        }
                    }
                }
            }
            litryn_justification_destroy(r.result);
        }
    }
    if (status != LITRYN_OK)
    {
        litryn_compose_prefix_destroy(e.composed.prefix);
        return status;
    }
    *out = e;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_finish_segment(builder *b, size_t last, state *summary)
{
    candidate *candidates = b->candidates.data;
    candidate *terminal = &candidates[last];
    if (!terminal->state_count)
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
        return LITRYN_OK;
    }
    state *states = b->states.data;
    size_t best = terminal->first_state;
    for (size_t i = best + 1; i < terminal->first_state + terminal->state_count; ++i)
    {
        if (litryn_optimizer_better(b, &states[i], &states[best]))
        {
            best = i;
        }
    }
    if (b->hyphen_free)
    {
        /* Every hyphenated path adds at least the penalty's square to the entry's score and no
         * less overflow, so a best path below both is the full search's (passes). */
        const litryn_u64 p = b->request->scoring.automatic_hyphenation_penalty;
        if (states[best].overflow != summary->overflow || states[best].score < summary->score ||
            states[best].score - summary->score >= p * p)
        {
            b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
            return LITRYN_OK;
        }
    }
    *summary = states[best];
    summary->prefix = NULL;
    summary->taken = false;
    litryn_vector_clear(&b->reverse);
    for (size_t i = best; i != 0; i = states[i].predecessor)
    {
        TRY(litryn_vector_append(&b->reverse, &i, 1));
    }
    const size_t *path = b->reverse.data;
    for (size_t i = b->reverse.length; i > 0; --i)
    {
        const state *s = &((const state *)b->states.data)[path[i - 1]];
        if (s->taken)
        {
            TRY(litryn_optimizer_fast_take(b, s));
        }
        TRY(litryn_optimizer_set_state(b, s));
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_set_state(builder *b, const state *s)
{
    if (b->forced_capture)
    {
        TRY(litryn_vector_append(&b->forced, &s->candidate, 1));
    }
    for (size_t k = 0; k < s->record_count; ++k)
    {
        if (b->request->expansion_policy)
        {
            litryn_paragraph_expansion_line x = s->expansion_records[k];
            x.line = b->result->lines.length;
            TRY(litryn_vector_append(&b->result->expansion_lines, &x, 1));
            TRY(litryn_vector_append(&b->result->expansion_ranges, &s->expansion_range, 1));
        }
        TRY(litryn_vector_append(&b->result->lines, &s->records[k], 1));
        TRY(litryn_vector_append(&b->result->plan, &s->records[k].selected, 1));
        if (b->request->tracking_policy)
        {
            litryn_paragraph_tracking_line t = s->tracking_records[k];
            t.line = b->result->lines.length - 1;
            TRY(litryn_vector_append(&b->result->tracking_lines, &t, 1));
        }
        TRY(litryn_vector_append(&b->result->fast_lines, &s->fast_records, 1));
        TRY(litryn_optimizer_fast_select(b, s));
    }
    return LITRYN_OK;
}

/* A quarter-turned cell's paragraph (litryn_paragraph_flow.cell_measures) is measured at its
 * measure less its indents in every region, as a spanning paragraph at its span's: the measure
 * its indents are taken from; any other keeps `otherwise`. */
static litryn_layout_unit turned_measure(const builder *b, const litryn_paragraph_flow *flow,
                                         size_t pi, litryn_layout_unit otherwise)
{
    const litryn_layout_unit measure = flow ? litryn_paragraph_flow_cell_measure(flow, pi) : 0;
    if (!measure)
    {
        return otherwise;
    }
    return measure > INT64_MAX - b->paragraph_indent ? INT64_MAX : measure + b->paragraph_indent;
}

static void observe(builder *b, unsigned stage, size_t paragraph)
{
    if (b->request->observe_work)
    {
        b->request->observe_work(b->request->observe_work_user, stage, paragraph);
    }
}

/* Constraint resolution owns only proposed start floors and value-plan rollback.
 * It never moves composed glyphs to a different measure. Only a fully checked final plan
 * reaches ordinary replay. */
/* Whether a paragraph's drop cap stands whole in its first region (LANGUAGE §4): its lines
 * there are all it has or as many as the cap's, and a shorter paragraph's missing lines fit
 * below its last one. Its first region holds lines [at, next) of [at, end). */
static bool cap_fits(builder *b, size_t pi, const litryn_paragraph_optimizer_line *ls, size_t at,
                     size_t next, size_t end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(f, pi);
    const size_t lines = cap.lines;
    if (next - at < lines)
    {
        if (next < end)
        {
            return false;
        }
        const litryn_paragraph_optimizer_line *last = &ls[end - 1];
        const litryn_layout_unit bottom =
            last->flow.block_start + last->flow.above + last->flow.below;
        const litryn_layout_unit missing = (litryn_layout_unit)(lines - (end - at));
        /* Its missing lines' pitch fits below: pitch <= room / missing, as a product. */
        return cap.pitch <= INT64_MAX / missing &&
               litryn_optimizer_fits(b, last->flow.region, bottom, cap.pitch * missing);
    }
    return true;
}

/* Whether paragraph pi's run of lines [at, next), of its lines [first, end), is shorter than its
 * `orphans` (the first run, when lines follow) or `widows` (a later run) asks, in a region that
 * holds as many lines as the rule asks; a region holding fewer (a path's one, a short frame or
 * column) cannot keep it, and the rule does not apply there, nor to the widow after it, so a keep
 * never empties such a region or sets text overset. */
static litryn_paragraph_keep_reason run_short(const builder *b, size_t pi,
                                              const litryn_paragraph_optimizer_line *ls, size_t at,
                                              size_t next, size_t first, size_t end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t region = ls[at].flow.region;
    const size_t count = next - at;
    litryn_paragraph_keep_reason reason = LITRYN_PARAGRAPH_KEEP_NONE;
    size_t asked = 0;
    if (next < end && count < litryn_paragraph_flow_keep(f, pi).minimum_before)
    {
        reason = LITRYN_PARAGRAPH_KEEP_ORPHANS;
        asked = litryn_paragraph_flow_keep(f, pi).minimum_before;
    }
    else if (at != first && count < litryn_paragraph_flow_keep(f, pi).minimum_after)
    {
        reason = LITRYN_PARAGRAPH_KEEP_WIDOWS;
        asked = litryn_paragraph_flow_keep(f, pi).minimum_after;
    }
    if (reason == LITRYN_PARAGRAPH_KEEP_NONE ||
        !litryn_optimizer_region_holds(b, region, asked, ls[at].flow.above + ls[at].flow.below))
    {
        return LITRYN_PARAGRAPH_KEEP_NONE;
    }
    if (reason == LITRYN_PARAGRAPH_KEEP_WIDOWS)
    {
        /* A widow after a run whose region cannot keep that run's own rule: the region's size
         * made the split, which no keep moves. */
        size_t from = at - 1;
        while (from > first && ls[from - 1].flow.region == ls[at - 1].flow.region)
        {
            --from;
        }
        const size_t before = from == first ? litryn_paragraph_flow_keep(f, pi).minimum_before
                                            : litryn_paragraph_flow_keep(f, pi).minimum_after;
        if (!litryn_optimizer_region_holds(b, ls[from].flow.region, before,
                                           ls[from].flow.above + ls[from].flow.below))
        {
            return LITRYN_PARAGRAPH_KEEP_NONE;
        }
    }
    return reason;
}

/* A widow's cut (litryn_optimizer_cut): the run before the widow's [from, at) gives the lines the
 * widow's run [at, next) lacks, when what it keeps still meets its own rule and the paragraph's
 * cut moves earlier than any it has. */
static litryn_optimizer_cut widow_cut(const builder *b, size_t pi,
                                      const litryn_paragraph_optimizer_paragraph *p,
                                      const litryn_paragraph_optimizer_line *ls, size_t at,
                                      size_t next)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_optimizer_cut none = {.line = SIZE_MAX};
    if (pi >= b->cuts.length || litryn_paragraph_flow_lanes(f, pi))
    {
        return none;
    }
    const size_t missing = litryn_paragraph_flow_keep(f, pi).minimum_after - (next - at);
    size_t from = at - 1;
    while (from > p->first_line && ls[from - 1].flow.region == ls[at - 1].flow.region)
    {
        --from;
    }
    const size_t keeps = from == p->first_line ? litryn_paragraph_flow_keep(f, pi).minimum_before
                                               : litryn_paragraph_flow_keep(f, pi).minimum_after;
    const litryn_optimizer_cut had = ((const litryn_optimizer_cut *)b->cuts.data)[pi];
    const size_t line = at - p->first_line - missing;
    if (at - from <= missing || at - from - missing < keeps ||
        (had.line != SIZE_MAX && line >= had.line))
    {
        return none;
    }
    return (litryn_optimizer_cut){.line = line, .region = ls[at].flow.region};
}

litryn_paragraph_keep_reason litryn_optimizer_keep_violation(builder *b, size_t first, size_t last,
                                                             size_t *cause,
                                                             litryn_optimizer_cut *cut)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    size_t preceding = SIZE_MAX;
    size_t kept = 0; /* The lines of this paragraph the preceding one keeps with it. */
    cut->line = SIZE_MAX;
    /* Whether the group opens at its region's top, where moving it on gains nothing; for orphans
     * and widows, that region unless the next is taller (a page added after it is as tall). */
    bool top = false;
    size_t top_region = SIZE_MAX;
    for (size_t pi = first; pi <= last; ++pi)
    {
        if (ps[pi].line_count)
        {
            const size_t at = ps[pi].first_line;
            const size_t region = ls[at].flow.region;
            top = !at || ls[at - 1].flow.region != region;
            if (top && region < f->region_count &&
                (region + 1 >= f->region_count ||
                 f->regions[region + 1].extent <= f->regions[region].extent))
            {
                top_region = region;
            }
            break;
        }
    }
    for (size_t pi = first; pi <= last; ++pi)
    {
        ps[pi].unkept = LITRYN_PARAGRAPH_KEEP_NONE;
    }
    for (size_t pi = first; pi <= last; ++pi)
    {
        litryn_paragraph_optimizer_paragraph *p = &ps[pi];
        const bool cell = litryn_paragraph_flow_cell(f, pi) != 0;
        if (cell && b->table_overflow && p->line_count &&
            ls[p->first_line].flow.region < f->region_count)
        {
            /* A table's row reaches past its region's end (LANGUAGE §8). */
            *cause = pi;
            return LITRYN_PARAGRAPH_KEEP_WITH_NEXT;
        }
        if (!p->line_count)
        {
            continue;
        }
        size_t at = p->first_line;
        const size_t end = at + p->line_count;
        /* `keep-with-next: <lines>` (LANGUAGE §6): the preceding paragraph's last line and
         * this one's first `kept` lines, all of them when it has fewer, share a region. */
        for (size_t k = 0;
             preceding != SIZE_MAX && preceding < f->region_count && k < kept && k < p->line_count;
             ++k)
        {
            if (preceding != ls[at + k].flow.region)
            {
                *cause = pi;
                return LITRYN_PARAGRAPH_KEEP_WITH_NEXT;
            }
        }
        while (at < end)
        {
            size_t next = at + 1;
            while (next < end && ls[next].flow.region == ls[at].flow.region)
            {
                ++next;
            }
            if (ls[at].flow.region < f->region_count)
            {
                *cause = pi;
                if (next < end && cell)
                {
                    return LITRYN_PARAGRAPH_KEEP_WITH_NEXT; /* A table's cell never splits. */
                }
                const litryn_paragraph_keep_reason short_run =
                    run_short(b, pi, ls, at, next, p->first_line, end);
                if (short_run == LITRYN_PARAGRAPH_KEEP_ORPHANS)
                {
                    if (ls[at].flow.region != top_region)
                    {
                        return LITRYN_PARAGRAPH_KEEP_ORPHANS;
                    }
                    p->unkept = LITRYN_PARAGRAPH_KEEP_ORPHANS; /* Moved on, it would stand so. */
                }
                if (next < end && litryn_paragraph_flow_keep(f, pi).together && !top)
                {
                    return LITRYN_PARAGRAPH_KEEP_TOGETHER;
                }
                if (at == p->first_line && litryn_paragraph_flow_cap_at(f, pi).lines &&
                    !cap_fits(b, pi, ls, at, next, end))
                {
                    return LITRYN_PARAGRAPH_KEEP_ORPHANS; /* Its drop cap's lines are split. */
                }
                if (short_run == LITRYN_PARAGRAPH_KEEP_WIDOWS)
                {
                    /* The run before it ends early, or the group moves on; at its region's top,
                     * with no lines to give, the widow stands. */
                    *cut = widow_cut(b, pi, p, ls, at, next);
                    if (cut->line != SIZE_MAX || ls[p->first_line].flow.region != top_region)
                    {
                        return LITRYN_PARAGRAPH_KEEP_WIDOWS;
                    }
                    p->unkept = LITRYN_PARAGRAPH_KEEP_WIDOWS;
                }
                else if (short_run == LITRYN_PARAGRAPH_KEEP_NONE &&
                         ((next < end &&
                           next - at < litryn_paragraph_flow_keep(f, pi).minimum_before) ||
                          (at != p->first_line &&
                           next - at < litryn_paragraph_flow_keep(f, pi).minimum_after)))
                {
                    p->unkept =
                        next < end && next - at < litryn_paragraph_flow_keep(f, pi).minimum_before
                            ? LITRYN_PARAGRAPH_KEEP_ORPHANS
                            : LITRYN_PARAGRAPH_KEEP_WIDOWS;
                }
            }
            at = next;
        }
        preceding = ls[end - 1].flow.region;
        kept = litryn_paragraph_flow_keep(f, pi).with_next;
    }
    return LITRYN_PARAGRAPH_KEEP_NONE;
}

static void rewind_group(builder *b, size_t paragraph, size_t line)
{
    litryn_optimizer_clear_states(b);
    b->result->paragraphs.length = paragraph;
    b->result->lines.length = line;
    b->result->plan.length = line;
    b->result->fast_lines.length = line;
    if (b->request->expansion_policy)
    {
        b->result->expansion_lines.length = line;
        b->result->expansion_ranges.length = line;
    }
    if (b->request->tracking_policy)
    {
        b->result->tracking_lines.length = line;
    }
    litryn_optimizer_reuse_rewind(b, paragraph);
}

/* Whether segment [first, last] is searched first without automatic hyphenation breaks
 * (PARAGRAPH_OPTIMIZATION "Tolerance passes"): it has one, and its penalty exceeds the line
 * penalty, so that a path without one can cost less than any path with one. Its control, the
 * complete traversal, searches every segment once, so that it checks this search too. */
static bool hyphen_free_first(const builder *b, size_t first, size_t last)
{
    const litryn_paragraph_scoring *s = &b->request->scoring;
    if (b->options.complete_traversal || s->automatic_hyphenation_penalty <= s->line_penalty)
    {
        return false;
    }
    const candidate *c = b->candidates.data;
    for (size_t i = first; i <= last && i < b->candidates.length; ++i)
    {
        if (c[i].line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION)
        {
            return true;
        }
    }
    return false;
}

/* One mandatory segment, or a flow's whole paragraph, in the tolerance passes (litryn_optimizer_
 * pass): lines within tolerance only, then within twice it, then any line; the first pass that
 * reaches the segment's end selects. Where hyphen_free_first, the first pass is searched first
 * without automatic hyphenation breaks, which selects where litryn_optimizer_finish_segment
 * proves its best path the full pass's. A forced path and the line composer take one pass,
 * every edge admitted. */
static litryn_result passes(builder *b, litryn_optimizer_segment_fn segment, size_t first,
                            size_t last, size_t start, state *summary,
                            litryn_paragraph_optimizer_paragraph *p)
{
    if (segment == litryn_optimizer_line_segment || (b->forced.length && !b->forced_capture))
    {
        b->pass = LITRYN_OPTIMIZER_PASS_ANY;
        return segment(b, first, last, start, summary, p);
    }
    const state entry = *summary;
    if (hyphen_free_first(b, first, last))
    {
        ++b->report.interactive.hyphen_free_segments;
        b->pass = LITRYN_OPTIMIZER_PASS_WITHIN;
        b->hyphen_free = true;
        const litryn_result status = segment(b, first, last, start, summary, p);
        b->hyphen_free = false;
        if (status != LITRYN_OK ||
            b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE)
        {
            b->report.interactive.hyphen_free_selected += status == LITRYN_OK;
            b->pass = LITRYN_OPTIMIZER_PASS_ANY;
            p->pass =
                p->pass > LITRYN_OPTIMIZER_PASS_WITHIN ? p->pass : LITRYN_OPTIMIZER_PASS_WITHIN;
            return status;
        }
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
        *summary = entry;
    }
    for (unsigned pass = LITRYN_OPTIMIZER_PASS_WITHIN;; ++pass)
    {
        b->pass = pass;
        const litryn_result status = segment(b, first, last, start, summary, p);
        if (status != LITRYN_OK || pass == LITRYN_OPTIMIZER_PASS_ANY ||
            b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE)
        {
            b->pass = LITRYN_OPTIMIZER_PASS_ANY;
            p->pass = pass > p->pass ? pass : p->pass;
            return status;
        }
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
        *summary = entry;
    }
}

/* Select one paragraph's breaks with the uniform search, then rewind every
 * appended record. The flow search must reproduce exactly these lines. */
static litryn_result uniform_breaks(builder *b, litryn_optimizer_segment_fn segment, size_t start,
                                    litryn_paragraph_optimizer_paragraph *p)
{
    const size_t lines = b->result->lines.length;
    const size_t selected = litryn_optimizer_fast_selected(b);
    litryn_vector_clear(&b->forced);
    litryn_vector_clear(&b->forced_plan);
    b->forced_capture = true;
    state summary = {0};
    const candidate *c = b->candidates.data;
    size_t first = 0;
    litryn_result status = LITRYN_OK;
    for (size_t last = 0; status == LITRYN_OK && last < b->candidates.length; ++last)
    {
        if (!c[last].mandatory)
        {
            continue;
        }
        status = passes(b, segment, first, last, start, &summary, p);
        if (status != LITRYN_OK || b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            break;
        }
        first = last + 1;
        start = c[last].line.consumed_boundary;
    }
    b->forced_capture = false;
    if (status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        status = litryn_vector_append(&b->forced_plan,
                                      (const litryn_line_plan_line *)b->result->plan.data + lines,
                                      b->result->plan.length - lines);
    }
    litryn_optimizer_clear_states(b);
    b->result->lines.length = lines;
    b->result->plan.length = lines;
    b->result->fast_lines.length = lines;
    if (b->request->expansion_policy)
    {
        b->result->expansion_lines.length = lines;
        b->result->expansion_ranges.length = lines;
    }
    if (b->request->tracking_policy)
    {
        b->result->tracking_lines.length = lines;
    }
    litryn_optimizer_fast_rewind(b, selected);
    return status;
}

/* `hyphenate-across` (LANGUAGE §6): the consumed boundary of the first of the paragraph's lines
 * from `first` that ends at an automatic hyphen whose next line stands past a column, frame or page
 * turn it may not end: any later region for `false`; for `spread`, past a region that starts a page
 * that is not a right page (a page turn). SIZE_MAX if none. */
static size_t across_violation(const builder *b, size_t first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    for (size_t i = first; i + 1 < b->result->lines.length; ++i)
    {
        const size_t from = ls[i].flow.region, to = ls[i + 1].flow.region;
        if (ls[i].selected.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION || to <= from ||
            to >= f->region_count)
        {
            continue;
        }
        bool turn = b->request->scoring.across == 1;
        for (size_t r = from + 1; !turn && f->region_starts && r <= to; ++r)
        {
            turn = (f->region_starts[r] & 2u) && !(f->region_starts[r] & 8u);
        }
        if (turn)
        {
            return ls[i].selected.consumed_boundary;
        }
    }
    return SIZE_MAX;
}

/* Whether paragraph `pi`'s lines from `first` split leaving fewer lines on a side than its
 * `orphans` or `widows` asks (litryn_optimizer_keep_violation's rule, for one paragraph). */
static bool split_short(const builder *b, size_t pi, size_t first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_optimizer_line *ls = b->result->lines.data;
    const size_t end = b->result->lines.length;
    if (!f->keep_count)
    {
        return false;
    }
    for (size_t at = first, next; at < end; at = next)
    {
        for (next = at + 1; next < end && ls[next].flow.region == ls[at].flow.region; ++next)
        {
        }
        if (ls[at].flow.region < f->region_count &&
            run_short(b, pi, ls, at, next, first, end) != LITRYN_PARAGRAPH_KEEP_NONE)
        {
            return true;
        }
    }
    return false;
}

/* Undo a paragraph's composition from its first line `lines`, to compose it again. */
static void across_rewind(builder *b, size_t lines, size_t selected)
{
    litryn_optimizer_clear_states(b);
    b->result->lines.length = lines;
    b->result->plan.length = lines;
    b->result->fast_lines.length = lines;
    if (b->request->expansion_policy)
    {
        b->result->expansion_lines.length = lines;
        b->result->expansion_ranges.length = lines;
    }
    if (b->request->tracking_policy)
    {
        b->result->tracking_lines.length = lines;
    }
    litryn_optimizer_fast_rewind(b, selected);
}

static bool same_plan_line(const litryn_line_plan_line *a, const litryn_line_plan_line *b)
{
    return a->paragraph == b->paragraph && a->logical_start == b->logical_start &&
           a->visible_end == b->visible_end && a->consumed_boundary == b->consumed_boundary &&
           a->end == b->end && a->source == b->source && a->source_index == b->source_index &&
           a->word_start == b->word_start && a->word_length == b->word_length &&
           a->continuation == b->continuation;
}

/* Forgets the keep group's uniform break searches (litryn_optimizer_group_breaks). */
static void group_breaks_clear(builder *b)
{
    const litryn_optimizer_group_breaks *kept = b->group_breaks.data;
    for (size_t i = 0; i < b->group_breaks.length; ++i)
    {
        litryn_optimizer_resume_let_go(kept[i].resume);
    }
    litryn_vector_clear(&b->group_breaks);
    litryn_vector_clear(&b->group_forced);
    litryn_vector_clear(&b->group_plan);
    litryn_vector_clear(&b->group_found);
}

/* `from`'s elements [at, at + count) appended to `to`, cleared first. */
static litryn_result copy_range(litryn_vector *to, const litryn_vector *from, size_t at,
                                size_t count)
{
    litryn_vector_clear(to);
    return count ? litryn_vector_append(
                       to, (const unsigned char *)from->data + at * from->element_size, count)
                 : LITRYN_OK;
}

/* Paragraph pi's breaks by the uniform search (PARAGRAPH_OPTIMIZATION "Uniform breaks kept"):
 * where its keep group is set again in this build, the search its first placement made, which
 * read none of what moved (the cursor, a floor, a widow's cut): its forced path, plan, kept lines,
 * kept record and pass, with the work it did counted in the paragraph's (*before, *safe_before
 * lowered by it) unless *counted: a search for the paragraph already counted there, which sets
 * it. A search barring `hyphenate-across` hyphens is made each time. Under
 * reuse_verify the search is made again and must find the same. */
static litryn_result group_uniform_breaks(builder *b, size_t pi,
                                          litryn_optimizer_segment_fn segment, size_t start,
                                          litryn_paragraph_optimizer_paragraph *p,
                                          litryn_paragraph_optimizer_work *before,
                                          size_t *safe_before, bool *counted)
{
    const bool was_counted = *counted;
    *counted = true;
    if (b->across_count)
    {
        return uniform_breaks(b, segment, start, p);
    }
    const litryn_optimizer_group_breaks *kept = b->group_breaks.data;
    for (size_t i = 0; i < b->group_breaks.length; ++i)
    {
        const litryn_optimizer_group_breaks *k = &kept[i];
        if (k->paragraph != pi)
        {
            continue;
        }
        if (b->request->reuse_verify)
        {
            const litryn_optimizer_group_breaks was = *k;
            TRY(uniform_breaks(b, segment, start, p));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            const size_t *forced = b->forced.data;
            const size_t *kept_forced = (const size_t *)b->group_forced.data + was.forced_at;
            const litryn_line_plan_line *plan = b->forced_plan.data;
            const litryn_line_plan_line *kept_plan =
                (const litryn_line_plan_line *)b->group_plan.data + was.plan_at;
            const litryn_optimizer_found *found = b->found.data;
            const litryn_optimizer_found *kept_found =
                (const litryn_optimizer_found *)b->group_found.data + was.found_at;
            bool same = b->forced.length == was.forced_count &&
                        b->forced_plan.length == was.plan_count &&
                        b->found.length == was.found_count && p->pass == was.pass;
            for (size_t j = 0; same && j < was.forced_count; ++j)
            {
                same = forced[j] == kept_forced[j];
            }
            for (size_t j = 0; same && j < was.plan_count; ++j)
            {
                same = same_plan_line(&plan[j], &kept_plan[j]);
            }
            for (size_t j = 0; same && j < was.found_count; ++j)
            {
                same = found[j].plan == kept_found[j].plan && found[j].line == kept_found[j].line &&
                       found[j].count == kept_found[j].count;
            }
            return same ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(copy_range(&b->forced, &b->group_forced, k->forced_at, k->forced_count));
        TRY(copy_range(&b->forced_plan, &b->group_plan, k->plan_at, k->plan_count));
        TRY(copy_range(&b->found, &b->group_found, k->found_at, k->found_count));
        litryn_optimizer_resume_hold(k->resume);
        litryn_optimizer_resume_let_go(b->paragraph_resume);
        b->paragraph_resume = k->resume;
        p->pass = k->pass > p->pass ? k->pass : p->pass;
        p->peak_active_states = k->peak_active_states > p->peak_active_states
                                    ? k->peak_active_states
                                    : p->peak_active_states;
        if (!was_counted)
        {
            before->states -= k->states;
            before->edges -= k->edges;
            before->refused_edges -= k->refused_edges;
            before->materialized_edges -= k->materialized_edges;
            *safe_before -= k->safe;
        }
        ++b->report.work.uniform_breaks_kept;
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_work was = b->report.work;
    const size_t safe = b->report.interactive.safe_queries +
                        b->report.interactive.prepared_reuse_edges +
                        b->report.interactive.compact_prefix_safe_edges;
    TRY(uniform_breaks(b, segment, start, p));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_group_breaks k = {
        .paragraph = pi,
        .forced_at = b->group_forced.length,
        .forced_count = b->forced.length,
        .plan_at = b->group_plan.length,
        .plan_count = b->forced_plan.length,
        .found_at = b->group_found.length,
        .found_count = b->found.length,
        .resume = b->paragraph_resume,
        .pass = p->pass,
        .peak_active_states = p->peak_active_states,
        .states = b->report.work.states - was.states,
        .edges = b->report.work.edges - was.edges,
        .refused_edges = b->report.work.refused_edges - was.refused_edges,
        .materialized_edges = b->report.work.materialized_edges - was.materialized_edges,
        .safe = b->report.interactive.safe_queries + b->report.interactive.prepared_reuse_edges +
                b->report.interactive.compact_prefix_safe_edges - safe};
    TRY(litryn_vector_append(&b->group_forced, b->forced.data, b->forced.length));
    TRY(litryn_vector_append(&b->group_plan, b->forced_plan.data, b->forced_plan.length));
    TRY(litryn_vector_append(&b->group_found, b->found.data, b->found.length));
    TRY(litryn_vector_append(&b->group_breaks, &k, 1));
    litryn_optimizer_resume_hold(k.resume);
    return LITRYN_OK;
}

/* Lines [from, end)'s spacing against their plans. */
static litryn_result check_spacing(builder *b, litryn_justification_reader *vr, size_t from,
                                   size_t end)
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
static bool checked_run(const builder *b, bool local, size_t line_count, size_t *at, size_t *from,
                        size_t *end)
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

/* Where placing stands between paragraphs: the paragraph to place next, the first of its keep
 * group and what the group started from, the automatic hyphenation candidates taken so far, the
 * phase (footnote bodies first). */
typedef struct place_state
{
    const litryn_paragraph_optimizer_request *base_request;
    size_t pi, group, group_line, group_automatic, group_selected, automatic;
    litryn_optimizer_cursor group_cursor;
    bool note_phase;
} place_state;

/* Places paragraphs from st->pi on: to the text's end (or, placing footnote bodies first, to
 * their end, ready to place the text from its start), or, given `stop`, until a keep group starts
 * at a paragraph at or past it. */
static litryn_result place(builder *b, litryn_optimizer_segment_fn segment, place_state *st,
                           size_t stop)
{
    for (;;)
    {
        if (st->pi == b->breaks.paragraph_count)
        {
            if (!st->note_phase)
            {
                break;
            }
            if (st->automatic != b->hyphens.candidate_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(litryn_optimizer_notes_heights(b));
            TRY(litryn_optimizer_reuse_bodies(b, false));
            TRY(litryn_optimizer_reuse_notes(b));
            rewind_group(b, 0, 0);
            litryn_optimizer_fast_rewind(b, 0);
            group_breaks_clear(b);
            st->note_phase = false;
            st->pi = st->group = 0;
            st->automatic = 0;
            b->cursor = (litryn_optimizer_cursor){0};
            break; /* The text is placed next (build). */
        }
        if (st->pi == b->notes_from && !st->note_phase)
        {
            /* The bodies compose again as they did alone; their lines are placed after the loop
             * (litryn_optimizer_notes_finish). */
            b->text_end = b->cursor;
        }
        if (st->pi >= b->notes_from &&
            (st->pi == b->notes_from ||
             b->request->flow->note_bodies[st->pi] != b->request->flow->note_bodies[st->pi - 1]))
        {
            /* Each note from the virtual suffix's top: its plan is found by its own key, however
             * many lines the notes before it took. */
            b->cursor = (litryn_optimizer_cursor){.region = b->request->flow->region_count};
        }
        b->report.paragraph = st->pi;
        if (st->base_request->settings_count)
        {
            b->active_request = *st->base_request;
            b->active_request.scoring = st->base_request->paragraph_scoring[st->pi];
            b->active_request.start_aligned = st->base_request->paragraph_start_aligned[st->pi];
            b->active_request.justify_last = st->base_request->paragraph_justify_last &&
                                             st->base_request->paragraph_justify_last[st->pi];
            if (b->active_request.start_aligned)
            {
                b->active_request.spacing_policy = NULL;
            }
            if (!st->base_request->paragraph_fitting[st->pi])
            {
                b->active_request.fitting = NULL;
            }
            b->request = &b->active_request;
        }
        /* A paragraph of another span class closes the band and opens its own: a keep group
         * starts there (litryn_paragraph_flow.span_columns). */
        bool band_changed = false;
        TRY(litryn_optimizer_band_change(b, st->pi, &band_changed));
        if (band_changed && st->group != st->pi)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Groups end at a class change. */
        }
        if (b->entries.length)
        {
            ((litryn_optimizer_cursor *)b->entries.data)[st->pi] = b->cursor;
        }
        if (st->pi == st->group)
        {
            st->group_line = b->result->lines.length;
            st->group_automatic = st->automatic;
            st->group_selected = litryn_optimizer_fast_selected(b);
            st->group_cursor = b->cursor;
        }
        const litryn_paragraph_flow *flow = b->request->flow;
        const litryn_optimizer_segment_fn compose =
            litryn_optimizer_line_oriented(b, st->pi) ? litryn_optimizer_line_segment : segment;
        litryn_paragraph_optimizer_paragraph p = {
            .input_paragraph = st->pi,
            .first_line = b->result->lines.length,
            .start_region_floor = flow ? litryn_paragraph_flow_start_region(flow, st->pi) : 0,
            .floor_reason =
                b->floor_reasons ? b->floor_reasons[st->pi] : LITRYN_PARAGRAPH_KEEP_NONE,
            .floor_cause = b->floor_causes ? b->floor_causes[st->pi] : 0};
        b->paragraph_first_line = p.first_line;
        b->paragraph_indent = flow ? litryn_paragraph_flow_indent(flow, st->pi) : 0;
        const litryn_paragraph_flow_cap cap =
            flow ? litryn_paragraph_flow_cap_at(flow, st->pi) : (litryn_paragraph_flow_cap){0};
        b->cap_lines = cap.lines;
        b->cap_width = cap.width;
        b->cap_pitch = cap.pitch;
        /* The cap's end and the first line's are bytes from the paragraph's start. */
        const size_t origin = b->breaks.paragraphs[st->pi].logical_start;
        b->cap_end = cap.lines ? origin + cap.end : 0;
        b->cap_bar = SIZE_MAX;
        const size_t first_end =
            flow ? litryn_paragraph_flow_first_line_end(flow, st->pi) : SIZE_MAX;
        b->first_end = first_end == SIZE_MAX ? SIZE_MAX : origin + first_end;
        b->unbroken = flow && litryn_paragraph_flow_cell_measure(flow, st->pi) != 0;
        b->first_indent = flow ? litryn_paragraph_flow_line_indent(flow, st->pi, 0) : 0;
        b->body_measure = b->request->max_inline_advance > b->paragraph_indent
                              ? b->request->max_inline_advance - b->paragraph_indent
                              : 1;
        /* The paragraph's indent and first indent never sum below zero (line_indents). */
        b->first_measure =
            b->request->max_inline_advance > b->paragraph_indent + b->first_indent
                ? b->request->max_inline_advance - b->paragraph_indent - b->first_indent
                : 1;
        b->search_measure = b->following_measure = b->body_measure;
        /* A split paragraph's lines are measured in its lane as in a column of the lane's width
         * (litryn_paragraph_flow.split_measures): its first line in the first lane. */
        b->split_lanes = flow ? litryn_paragraph_flow_lanes(flow, st->pi) : 0;
        /* A spanning paragraph's are measured likewise in a region of its span's width. */
        b->span_measure = flow && litryn_paragraph_flow_span(flow, st->pi) > 1 && b->band_flow
                              ? litryn_paragraph_flow_span_measure(flow, st->pi)
                              : 0;
        /* A body's measure, wherever it is set: the regions' own in a uniform story, whose route
         * it then takes, else the narrowest. */
        if (flow && flow->note_count && st->pi >= b->notes_from && flow->note_measure &&
            !(b->uniform_flow && flow->note_measure == flow->regions[0].measure))
        {
            b->span_measure = flow->note_measure;
        }
        b->span_measure = turned_measure(b, flow, st->pi, b->span_measure);
        if (b->split_lanes || b->span_measure)
        {
            const litryn_layout_unit lane =
                b->split_lanes ? litryn_paragraph_flow_lane_measure(flow, st->pi) : b->span_measure;
            b->body_measure = lane > b->paragraph_indent ? lane - b->paragraph_indent : 1;
            b->first_measure = lane > b->paragraph_indent + b->first_indent
                                   ? lane - b->paragraph_indent - b->first_indent
                                   : 1;
            b->search_measure = b->following_measure = b->body_measure;
        }
        litryn_paragraph_optimizer_work before = b->report.work;
        size_t safe_before = b->report.interactive.safe_queries +
                             b->report.interactive.prepared_reuse_edges +
                             b->report.interactive.compact_prefix_safe_edges;
        observe(b, 0, st->pi);
        b->hyphen_base = st->automatic;
        b->hyphen_count = litryn_hyphenation_candidates_from(&b->hyphens, st->pi, st->automatic);
        const bool kept_paragraph = litryn_optimizer_reuse_kept(b, st->pi);
        b->candidates_kept =
            kept_paragraph ? b->breaks.paragraphs[st->pi].opportunity_count + b->hyphen_count : 0;
        if (kept_paragraph && !b->request->reuse_verify)
        {
            /* Its candidates are its last ones (its key holds them): collected only if its plan
             * is not taken. */
            litryn_vector_clear(&b->candidates);
            b->candidates_ready = false;
            st->automatic += b->hyphen_count;
        }
        else
        {
            TRY(collect(b, st->pi, &st->automatic));
            b->candidates_ready = true;
        }
        bool reused = false;
        bool replayed = false;
        litryn_vector_clear(&b->found);
        litryn_optimizer_resume_let_go(b->paragraph_resume);
        b->paragraph_resume = NULL;
        observe(b, 1, st->pi);
        const litryn_optimizer_group current = {st->group, st->group_line, st->group_automatic,
                                                st->group_selected, st->group_cursor};
        TRY(litryn_optimizer_table_open(b, st->pi, &current));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        /* The bodies alone take and give plans only through their scratch store. */
        const bool reusing = !st->note_phase || b->reuse_bodies;
        if (reusing)
        {
            TRY(litryn_optimizer_reuse_load(b, st->pi, &reused, &replayed));
        }
        if (reused)
        {
            const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
            litryn_paragraph_optimizer_paragraph *loaded =
                (litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
                b->result->paragraphs.length - 1;
            loaded->floor_reason =
                b->floor_reasons ? b->floor_reasons[st->pi] : LITRYN_PARAGRAPH_KEEP_NONE;
            loaded->floor_cause = b->floor_causes ? b->floor_causes[st->pi] : 0;
            TRY(litryn_optimizer_reuse_save(b, st->pi, &ps[b->result->paragraphs.length - 1]));
            goto paragraph_complete;
        }
        /* A plan found elsewhere in a uniform story is its forced path, placed by the exact
         * search, whose lines are composed at their measure (flow_measure) and never read the
         * index: its paragraph is not indexed. Its candidates are collected only if that search
         * runs, its lines not set without it (litryn_optimizer_reuse_restack). */
        const bool forced_exact = replayed && b->uniform_flow && b->fast && compose == segment &&
                                  !b->cap_lines && !b->span_measure && b->first_end == SIZE_MAX;
        if (!forced_exact)
        {
            TRY(replayed ? litryn_optimizer_reuse_forced(b, st->pi)
                         : litryn_optimizer_candidates(b, st->pi));
            TRY(litryn_optimizer_fast_paragraph(b, st->pi));
        }
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        observe(b, 2, st->pi);
        size_t first = 0;
        size_t start = b->breaks.paragraphs[st->pi].logical_start;
        /* A break the position already satisfies does nothing (LANGUAGE §7): nothing is set
         * yet in a region that starts the column, frame or page it asks for. */
        const unsigned kind = flow ? litryn_paragraph_flow_break(flow, st->pi) : 0;
        if (kind && b->cursor.region < flow->region_count &&
            !(b->cursor.used == 0 &&
              (kind == 1 || (flow->region_starts &&
                             (flow->region_starts[b->cursor.region] & (1u << (kind - 2)))))))
        {
            litryn_optimizer_next_region(b, &b->cursor);
            while (kind > 1 && b->cursor.region < flow->region_count &&
                   (!flow->region_starts ||
                    !(flow->region_starts[b->cursor.region] & (1u << (kind - 2)))))
            {
                litryn_optimizer_next_region(b, &b->cursor);
            }
        }
        while (flow && b->cursor.region < litryn_paragraph_flow_start_region(flow, st->pi))
        {
            litryn_optimizer_next_region(b, &b->cursor);
        }
        if (b->request->flow && b->request->flow->spacing_count)
        {
            TRY(litryn_optimizer_flow_before(b, st->pi));
        }
        state summary = {.cursor = b->cursor};
        const litryn_optimizer_cursor start_cursor = b->cursor;
        candidate *c = b->candidates.data;
        if (b->request->line_measure_count || b->request->flow)
        {
            /* With changing widths, a locally cheaper forced-line prefix can
             * leave a more expensive suffix. Select one complete paragraph path. */
            if (!forced_exact && (!b->candidates.length || !c[b->candidates.length - 1].mandatory))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* `hyphenate-across`: where a line ends at an automatic hyphen before a turn it may
             * not end, the paragraph is composed again without that hyphen, at most
             * LITRYN_OPTIMIZER_ACROSS_BARS times; a composition that sets a line further past its
             * tolerance or splits short of its orphans or widows is composed as before instead.
             * Not beside footnotes or spans, whose placements a paragraph's composition records
             * beyond its lines. */
            const bool across = b->request->scoring.across && !replayed &&
                                !b->request->flow->note_count && !b->band_flow;
            const litryn_paragraph_optimizer_paragraph opened = p;
            const size_t opened_selected = litryn_optimizer_fast_selected(b);
            unsigned first_pass = 0;
            size_t first_beyond = 0;
            bool first_short = false, reverted = false;
            bool breaks_counted = false;
            b->across_count = 0;
        recompose:;
            litryn_vector_clear(&b->found);
            litryn_optimizer_resume_let_go(b->paragraph_resume);
            b->paragraph_resume = NULL;
            litryn_optimizer_segment_fn flow_compose = compose;
            /* A drop cap's lines have their own measures, a span's and a lane's are not the
             * index's, and a first line's break is forced: placed by the exact search. A split
             * paragraph's plan found elsewhere (replayed) is its forced path there, at its lanes'
             * measure. */
            if (replayed && b->split_lanes && b->uniform_flow && b->fast && compose == segment &&
                !b->cap_lines && !b->span_measure && b->first_end == SIZE_MAX)
            {
                flow_compose = litryn_optimizer_exact_segment;
            }
            else if (b->uniform_flow && b->fast && compose == segment && !b->cap_lines &&
                     !b->span_measure && !b->split_lanes && b->first_end == SIZE_MAX)
            {
                if (!replayed)
                {
                    TRY(group_uniform_breaks(b, st->pi, segment, start, &p, &before, &safe_before,
                                             &breaks_counted));
                }
                if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
                {
                    return LITRYN_OK;
                }
                flow_compose = litryn_optimizer_exact_segment;
            }
            else if (replayed)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const size_t paragraph_line = b->result->plan.length;
            /* A plan found elsewhere is placed without its search where only placement decides
             * where its lines stand. */
            bool restacked = false;
            if (forced_exact && flow_compose == litryn_optimizer_exact_segment)
            {
                TRY(litryn_optimizer_reuse_restack(b, st->pi, &summary, &restacked));
            }
            if (forced_exact && !restacked)
            {
                TRY(litryn_optimizer_reuse_forced(b, st->pi));
                c = b->candidates.data;
                if (!b->candidates.length || !c[b->candidates.length - 1].mandatory)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            litryn_result composed =
                restacked
                    ? LITRYN_OK
                    : passes(b, flow_compose, 0, b->candidates.length - 1, start, &summary, &p);
            litryn_vector_clear(&b->forced);
            TRY(composed);
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            if (flow_compose != compose)
            {
                const litryn_line_plan_line *expected = b->forced_plan.data;
                const litryn_line_plan_line *actual =
                    (const litryn_line_plan_line *)b->result->plan.data + paragraph_line;
                if (b->result->plan.length - paragraph_line != b->forced_plan.length)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                for (size_t i = 0; i < b->forced_plan.length; ++i)
                {
                    if (!same_plan_line(&expected[i], &actual[i]))
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                }
            }
            if (across && !reverted)
            {
                const size_t bar = across_violation(b, paragraph_line);
                const litryn_paragraph_optimizer_line *set = b->result->lines.data;
                size_t beyond = 0;
                for (size_t i = paragraph_line; i < b->result->lines.length; ++i)
                {
                    beyond += set[i].tolerance == LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
                }
                const bool short_split = split_short(b, st->pi, paragraph_line);
                if (!b->across_count)
                {
                    first_pass = p.pass;
                    first_beyond = beyond;
                    first_short = short_split;
                }
                /* Kept only where no line is set further past its tolerance and no split leaves
                 * fewer lines than its orphans and widows ask. */
                const bool worse =
                    b->across_count &&
                    (p.pass > first_pass || beyond > first_beyond || (short_split && !first_short));
                if (worse || (bar != SIZE_MAX && b->across_count < LITRYN_OPTIMIZER_ACROSS_BARS))
                {
                    b->across_count -= worse;
                    reverted = worse;
                    if (!worse)
                    {
                        b->across_barred[b->across_count++] = bar;
                    }
                    ++b->report.work.across_recompositions;
                    across_rewind(b, paragraph_line, opened_selected);
                    p = opened;
                    b->cursor = start_cursor;
                    summary = (state){.cursor = start_cursor};
                    goto recompose;
                }
            }
            b->across_count = 0;
            first = b->candidates.length;
        }
        for (size_t last = 0; last < b->candidates.length; ++last)
        {
            if (b->request->line_measure_count || b->request->flow)
            {
                break;
            }
            if (!c[last].mandatory)
            {
                continue;
            }
            TRY(passes(b, compose, first, last, start, &summary, &p));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
            first = last + 1;
            start = c[last].line.consumed_boundary;
        }
        if (first != b->candidates.length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        b->cursor = summary.cursor;
        b->cursor.row_next = 0; /* A row closes with its paragraph. */
        b->cursor.row_top = b->cursor.row_above = b->cursor.row_below = 0;
        if (b->split_lanes)
        {
            /* Its lanes (litryn_paragraph_flow.split_lanes): set again from where its first line
             * could start, past its before-space. */
            b->cursor = start_cursor;
            TRY(litryn_optimizer_place_lanes(b, b->split_lanes, p.first_line,
                                             b->result->lines.length));
        }
        const size_t composed_lines = b->result->lines.length - p.first_line;
        if (b->cap_lines > composed_lines)
        {
            /* A paragraph shorter than its drop cap ends where the cap's last line would, or at its
             * region's end: this extent and the after-space are cut there alike. */
            const litryn_layout_unit missing = (litryn_layout_unit)(b->cap_lines - composed_lines);
            if (b->cap_pitch > INT64_MAX / missing)
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(litryn_optimizer_flow_spacing(b, missing * b->cap_pitch));
        }
        if (b->request->flow && b->request->flow->spacing_count)
        {
            TRY(litryn_optimizer_flow_spacing(
                b, litryn_paragraph_flow_spacing(b->request->flow, st->pi).after));
        }
        p.line_count = b->result->lines.length - p.first_line;
        const litryn_paragraph_optimizer_line *set = b->result->lines.data;
        for (size_t i = p.first_line; i < b->result->lines.length; ++i)
        {
            p.beyond_tolerance += set[i].tolerance == LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
        }
        p.demerits = summary.score;
        p.demerit_parts = summary.parts;
        p.overflow = summary.overflow;
        p.automatic_hyphens = summary.automatic;
        p.discretionaries = summary.discretionaries;
        p.authored_discretionaries = p.discretionaries - p.automatic_hyphens;
        p.states = b->report.work.states - before.states;
        p.edges = b->report.work.edges - before.edges;
        p.refusals = b->report.work.refused_edges - before.refused_edges;
        if (b->interactive)
        {
            if (b->report.interactive.safe_queries + b->report.interactive.prepared_reuse_edges +
                    b->report.interactive.compact_prefix_safe_edges ==
                safe_before)
            {
                p.mode = LITRYN_PARAGRAPH_EXACT_FALLBACK;
                ++b->report.interactive.exact_fallbacks;
            }
            else if (b->report.work.materialized_edges == before.materialized_edges)
            {
                p.mode = LITRYN_PARAGRAPH_FAST;
                ++b->report.interactive.fast_paragraphs;
            }
            else
            {
                p.mode = LITRYN_PARAGRAPH_MIXED_FAST_EXACT;
                ++b->report.interactive.mixed_paragraphs;
            }
        }
        TRY(litryn_optimizer_reuse_origins(b, st->pi, &p, replayed));
        p.identity = litryn_optimizer_reuse_identity(b, st->pi);
        TRY(litryn_vector_append(&b->result->paragraphs, &p, 1));
        ++b->report.work.paragraphs;
        observe(b, 1, st->pi);
        if (reusing)
        {
            /* Its plan's body takes its kept search. */
            TRY(litryn_optimizer_reuse_save(b, st->pi, &p));
        }
        litryn_optimizer_resume_let_go(b->paragraph_resume);
        b->paragraph_resume = NULL;
    paragraph_complete:
        TRY(litryn_optimizer_table_close(b, st->pi, &current));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (b->table_redo)
        {
            /* A table's keep group placed again (LANGUAGE §8): the table's, now that its
             * footer rows' extent is known, or a row's, from the region its lines went on to. */
            const litryn_optimizer_group g = b->table_again;
            b->table_redo = false;
            rewind_group(b, g.paragraph, g.line);
            litryn_optimizer_fast_rewind(b, g.selected);
            b->cursor = g.cursor;
            st->automatic = g.automatic;
            st->pi = st->group = g.paragraph;
            continue;
        }
        if (!flow || !flow->keep_count || !litryn_paragraph_flow_keep(flow, st->pi).with_next ||
            st->pi + 1 == b->breaks.paragraph_count || st->pi + 1 == b->notes_from ||
            !litryn_optimizer_same_band(b, st->pi))
        {
            size_t cause = st->pi;
            litryn_optimizer_cut cut = {.line = SIZE_MAX};
            const litryn_paragraph_keep_reason broken =
                flow && flow->keep_count && !st->note_phase
                    ? litryn_optimizer_keep_violation(b, st->group, st->pi, &cause, &cut)
                    : LITRYN_PARAGRAPH_KEEP_NONE;
            if (broken != LITRYN_PARAGRAPH_KEEP_NONE && cut.line != SIZE_MAX)
            {
                /* A widow: the run before it ends early, and the group is set again with it. */
                ((litryn_optimizer_cut *)b->cuts.data)[cause] = cut;
                ++b->report.work.widow_cuts;
                rewind_group(b, st->group, st->group_line);
                litryn_optimizer_fast_rewind(b, st->group_selected);
                b->cursor = st->group_cursor;
                st->automatic = st->group_automatic;
                st->pi = st->group;
                continue;
            }
            if (broken != LITRYN_PARAGRAPH_KEEP_NONE)
            {
                const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
                const size_t region = lines[st->group_line].flow.region;
                if (region >= flow->region_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                size_t floor = region + 1;
                const unsigned transition = litryn_paragraph_flow_break(flow, st->group);
                while (transition > 1 && floor < flow->region_count &&
                       (!flow->region_starts ||
                        !(flow->region_starts[floor] & (1u << (transition - 2)))))
                {
                    ++floor;
                }
                ((size_t *)b->floors.data)[st->group] = floor;
                /* The group moves on: its cuts were where it stood. */
                for (size_t i = st->group; i <= st->pi; ++i)
                {
                    ((litryn_optimizer_cut *)b->cuts.data)[i].line = SIZE_MAX;
                }
                b->floor_reasons[st->group] = broken;
                b->floor_causes[st->group] = cause;
                rewind_group(b, st->group, st->group_line);
                litryn_optimizer_fast_rewind(b, st->group_selected);
                b->cursor = st->group_cursor;
                st->automatic = st->group_automatic;
                st->pi = st->group;
                continue;
            }
            st->group = st->pi + 1;
            group_breaks_clear(b);
        }
        ++st->pi;
        if (st->pi == st->group && st->pi >= stop)
        {
            break;
        }
    }
    b->request = st->base_request;
    return LITRYN_OK;
}

/* What placing from the walk needs (litryn_optimizer_place_fn). */
typedef struct placer
{
    builder *b;
    litryn_optimizer_segment_fn segment;
    const litryn_paragraph_optimizer_request *base_request;
} placer;

static litryn_result place_from(void *user, size_t from, size_t automatic, size_t stop,
                                size_t *reached, size_t *after)
{
    placer *p = user;
    place_state st = {
        .base_request = p->base_request, .pi = from, .group = from, .automatic = automatic};
    TRY(place(p->b, p->segment, &st, stop));
    *reached = st.pi;
    *after = st.automatic;
    return LITRYN_OK;
}

/* The walk's cold sequence (litryn_optimizer_cold_fn): the same request built whole, every
 * paragraph searched and placed, in a store of its own. */
static litryn_result build_cold(void *user, litryn_paragraph_reuse *store)
{
    const placer *p = user;
    const builder *b = p->b;
    litryn_paragraph_optimizer_request q = *p->base_request;
    q.reuse = store;
    q.local_edit = false;
    q.reuse_verify = false;
    litryn_paragraph_optimizer_report report;
    memset(&report, 0, sizeof(report));
    TRY(litryn_optimizer_build_common(b->result->allocator, &q, b->interactive ? &b->options : NULL,
                                      b->interactive, p->segment, &report, NULL, NULL));
    litryn_paragraph_optimizer_destroy(report.result);
    return report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY ? LITRYN_OK
                                                              : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result build(builder *b, litryn_optimizer_segment_fn segment)
{
    /* With footnotes (litryn_paragraph_flow.note_bodies) their bodies, the last paragraphs, are
     * composed first, alone, in the virtual suffix, which gives their lines' heights; the records
     * are dropped and every paragraph is composed in order, the bodies again where they were. */
    place_state st = {.base_request = b->request,
                      .note_phase = b->notes_from < b->breaks.paragraph_count};
    if (st.note_phase)
    {
        st.pi = st.group = b->notes_from;
        if (st.automatic < litryn_hyphenation_first_candidate(&b->hyphens, st.pi))
        {
            st.automatic = litryn_hyphenation_first_candidate(&b->hyphens, st.pi);
        }
        b->cursor = (litryn_optimizer_cursor){.region = b->request->flow->region_count};
        TRY(litryn_optimizer_reuse_bodies(b, true));
        TRY(place(b, segment, &st, SIZE_MAX));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    /* A local edit: the driver's walk over the last generation, which takes every paragraph it
     * does not place; else every paragraph is placed from where it left off. */
    placer walker = {.b = b, .segment = segment, .base_request = st.base_request};
    size_t from = 0;
    bool walked = false;
    TRY(litryn_optimizer_walk(b, place_from, build_cold, &walker, &from, &st.automatic, &walked));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    b->request = st.base_request;
    if (!walked)
    {
        st.pi = st.group = from;
        TRY(place(b, segment, &st, SIZE_MAX));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    const litryn_paragraph_optimizer_request *base_request = st.base_request;
    const size_t automatic = st.automatic;
    b->request = base_request;
    if (automatic != b->hyphens.candidate_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_optimizer_notes_finish(b));
    TRY(litryn_optimizer_balance(b));
    TRY(litryn_optimizer_anchors_finish(b));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK; /* A move beside a wrap (litryn_optimizer_anchors_finish). */
    }
    observe(b, 3, SIZE_MAX);
    litryn_optimizer_clear_states(b);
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
    size_t *map = NULL;
    litryn_vector takes;
    TRY(litryn_vector_init(&takes, b->result->allocator, sizeof(litryn_line_compose_take),
                           _Alignof(litryn_line_compose_take)));
    litryn_result found = litryn_optimizer_reuse_composition(b, &takes, &earlier, &map);
    if (found != LITRYN_OK)
    {
        litryn_vector_destroy(&takes);
        return found;
    }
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
            litryn_vector_destroy(&takes);
            litryn_deallocate(b->result->allocator, map, b->breaks.paragraph_count * sizeof(size_t),
                              _Alignof(size_t));
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        read.lines += first;
        read.line_count = past - first;
        read.origins = plan.origins ? &selected_lines[first].origin : NULL;
    }
    const litryn_result built = litryn_line_compose_build_plan(litryn_optimizer_reuse_allocator(b),
                                                               &compose, &read, &composed);
    litryn_vector_destroy(&takes);
    if (map && (built != LITRYN_OK || composed.outcome != LITRYN_LINE_COMPOSE_READY))
    {
        litryn_deallocate(b->result->allocator, map, b->breaks.paragraph_count * sizeof(size_t),
                          _Alignof(size_t));
        map = NULL;
    }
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
            if (map)
            {
                litryn_deallocate(b->result->allocator, map,
                                  b->breaks.paragraph_count * sizeof(size_t), _Alignof(size_t));
            }
            litryn_line_compose_destroy(composed.result);
            return checked;
        }
    }
    b->report.copied_paragraphs = composed.work.copied_paragraphs;
    /* Paragraphs composed, and the map over every paragraph the composition took them by. */
    b->report.counted.made += composed.work.paragraphs - composed.work.copied_paragraphs;
    b->report.counted.walked += map ? b->breaks.paragraph_count : 0;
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
    litryn_optimizer_reuse_justification(b, map, &kept_spacing);
    q.reuse = kept_spacing.map ? &kept_spacing : NULL;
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
    /* The expansion keeps what the justification kept, through the same map. */
    if (b->kept_map)
    {
        litryn_deallocate(b->result->allocator, b->kept_map,
                          b->breaks.paragraph_count * sizeof(size_t), _Alignof(size_t));
    }
    b->kept_map = map;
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
    size_t checked_from = 0, checked_end = 0;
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
        litryn_optimizer_reuse_expansion(b, b->kept_map, &kept_expansion);
        eq.reuse = kept_expansion.map ? &kept_expansion : NULL;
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
            const litryn_tracking_line *a = &tv.lines[i];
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
            if (tracking.line_count != v.line_count || (v.line_count && !tracking.lines))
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
                    tracking.lines ? tracking.lines[i].final_advance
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

/* Search-only callback accounting; replay uses the unwrapped ordinary request. */
static litryn_result search_font(void *user, const litryn_typesetting_font_request *q,
                                 litryn_typesetting_font *out)
{
    builder *b = user;
    ++b->report.interactive.search_resolver_calls;
    return b->request->resolve_font(b->request->font_user, q, out);
}

static litryn_result search_shape(void *user, const litryn_typesetting_shape_request *q,
                                  litryn_typesetting_emit_fn emit, void *sink, bool *accepted)
{
    builder *b = user;
    ++b->report.interactive.search_shaper_calls;
    return b->request->shape(b->request->shape_user, q, emit, sink, accepted);
}

static litryn_result search_policy(void *user, const litryn_line_discretionary_policy_request *q,
                                   litryn_line_discretionary_transform *out, bool *available)
{
    builder *b = user;
    ++b->report.interactive.ordinary_discretionary_search_calls;
    return b->request->discretionary_policy(b->request->discretionary_user, q, out, available);
}

/* Whether the edge from the paragraph's start to candidate `c` fits its first measure: the
 * search's own evaluation of that line, scored fit-first, leaves no overflow (LANGUAGE §4). */
static litryn_result first_fits(builder *b, const candidate *c, size_t start, bool *fits)
{
    evaluated e;
    TRY(litryn_optimizer_evaluate_measure(b, c, start, NULL, b->first_measure, b->body_measure, 0,
                                          &e));
    *fits = false;
    litryn_result status = LITRYN_OK;
    if (e.usable && e.count)
    {
        state line = {.fitness = LITRYN_PARAGRAPH_DECENT};
        status = litryn_optimizer_score_line(b, c, &e.facts[0], &e.lines[0], &e.expansion[0],
                                             &e.tracking[0], &line, 0);
        *fits = status == LITRYN_OK && line.records[0].overflow == 0;
    }
    litryn_compose_prefix_destroy(e.composed.prefix);
    return status;
}

/* litryn_paragraph_optimizer_first_lines: each asked paragraph set up as build() sets it up, its
 * candidates to its first mandatory one tried in order. */
static litryn_result first_fit_all(builder *b, size_t *ends)
{
    const litryn_paragraph_optimizer_request *base = b->request;
    const litryn_paragraph_flow *flow = base->flow;
    size_t automatic = 0;
    for (size_t pi = 0; pi < b->breaks.paragraph_count; ++pi)
    {
        if (automatic < litryn_hyphenation_first_candidate(&b->hyphens, pi))
        {
            automatic = litryn_hyphenation_first_candidate(&b->hyphens, pi);
        }
        if (ends[pi] != LITRYN_PARAGRAPH_FIRST_LINE_ASKED &&
            ends[pi] != LITRYN_PARAGRAPH_FIRST_LINE_HYPHENATED)
        {
            continue;
        }
        const bool hyphenated = ends[pi] == LITRYN_PARAGRAPH_FIRST_LINE_HYPHENATED;
        b->request = base;
        if (base->settings_count)
        {
            b->active_request = *base;
            b->active_request.scoring = base->paragraph_scoring[pi];
            b->active_request.start_aligned = base->paragraph_start_aligned[pi];
            b->active_request.justify_last =
                base->paragraph_justify_last && base->paragraph_justify_last[pi];
            if (b->active_request.start_aligned)
            {
                b->active_request.spacing_policy = NULL;
            }
            if (!base->paragraph_fitting[pi])
            {
                b->active_request.fitting = NULL;
            }
            b->request = &b->active_request;
        }
        b->report.paragraph = pi;
        b->paragraph_indent = flow ? litryn_paragraph_flow_indent(flow, pi) : 0;
        const litryn_paragraph_flow_cap cap =
            flow ? litryn_paragraph_flow_cap_at(flow, pi) : (litryn_paragraph_flow_cap){0};
        b->cap_lines = cap.lines;
        b->cap_width = cap.width;
        b->cap_end = cap.lines ? b->breaks.paragraphs[pi].logical_start + cap.end : 0;
        b->cap_bar = SIZE_MAX;
        b->first_end = SIZE_MAX;
        b->first_indent = flow ? litryn_paragraph_flow_line_indent(flow, pi, 0) : 0;
        /* Where regions differ, at the narrowest, as lanes and spans are measured. */
        const litryn_layout_unit measure =
            b->narrowest ? b->narrowest : b->request->max_inline_advance;
        b->body_measure = measure > b->paragraph_indent ? measure - b->paragraph_indent : 1;
        b->first_measure = measure > b->paragraph_indent + b->first_indent
                               ? measure - b->paragraph_indent - b->first_indent
                               : 1;
        b->search_measure = b->following_measure = b->body_measure;
        /* A split paragraph's first line is in its first lane (litryn_paragraph_flow
         * .split_measures), measured as build() measures it. */
        b->split_lanes = flow ? litryn_paragraph_flow_lanes(flow, pi) : 0;
        /* A spanning paragraph's, likewise, in its span's width. */
        b->span_measure = flow && litryn_paragraph_flow_span(flow, pi) > 1 && b->band_flow
                              ? litryn_paragraph_flow_span_measure(flow, pi)
                              : 0;
        b->span_measure = turned_measure(b, flow, pi, b->span_measure);
        if (b->split_lanes || b->span_measure)
        {
            const litryn_layout_unit lane =
                b->split_lanes ? litryn_paragraph_flow_lane_measure(flow, pi) : b->span_measure;
            b->body_measure = lane > b->paragraph_indent ? lane - b->paragraph_indent : 1;
            b->first_measure = lane > b->paragraph_indent + b->first_indent
                                   ? lane - b->paragraph_indent - b->first_indent
                                   : 1;
        }
        size_t at = automatic;
        TRY(collect(b, pi, &at));
        const candidate *cs = b->candidates.data;
        const size_t count = b->candidates.length;
        size_t last = 0;
        while (last < count && !cs[last].mandatory)
        {
            ++last;
        }
        if (last == count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A paragraph ends in a mandatory break. */
        }
        const size_t start = b->breaks.paragraphs[pi].logical_start;
        size_t chosen = SIZE_MAX;
        bool fitted = false;
        unsigned misses = 0;
        for (size_t ci = 0; ci <= last; ++ci)
        {
            const candidate *c = &cs[ci];
            /* An automatic hyphen only where the style keeps the face: the prose policy
             * hyphenates within one face, and the word's rest, after the first line, takes the
             * face of the paragraph's own text, which this probe does not shape. An authored
             * discretionary break (`\\-`) is one wherever written. */
            const bool hyphen = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            if (litryn_optimizer_cap_barred(b, c, 0, count - 1) || (hyphen && !hyphenated))
            {
                continue;
            }
            bool fits;
            TRY(first_fits(b, c, start, &fits));
            const size_t zoned = fits ? litryn_optimizer_zone_start(b, ci, start) : SIZE_MAX;
            if (zoned != SIZE_MAX)
            {
                /* Its hyphenate zone (LANGUAGE §6) bars it as the search would. */
                evaluated before;
                TRY(litryn_optimizer_evaluate_measure(b, &cs[zoned], start, NULL, b->first_measure,
                                                      b->body_measure, 0, &before));
                const bool barred = litryn_optimizer_zone_bars(b, &before);
                litryn_compose_prefix_destroy(before.composed.prefix);
                if (barred)
                {
                    continue;
                }
            }
            /* With none fitting, the first word end or authored break: never a hyphen inside the
             * first word. */
            if (fits || (!fitted && !hyphen))
            {
                chosen = fits || chosen == SIZE_MAX ? ci : chosen;
            }
            fitted |= fits;
            misses = fits ? 0 : misses + (!c->authored && !c->mandatory && !hyphen);
            /* Fit is not monotone in the break: a later break can fit where a last letter's
             * protrusion or negative tracking made an earlier one overflow. Past two word ends in
             * a row that overflow, every later line holds both words and more. */
            if (misses == 2)
            {
                break;
            }
        }
        if (chosen == SIZE_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        ends[pi] = cs[chosen].line.consumed_boundary;
    }
    b->request = base;
    return LITRYN_OK;
}

/* The widest unbroken line (litryn_paragraph_optimizer_unbroken_widths) of each asked
 * paragraph, set up as build() sets it up: each line from its start or a mandatory break to the
 * next mandatory one, evaluated as the search evaluates that edge, needs the measure at which its
 * score has no overflow, its effective natural advance less what its target exceeds its measure
 * by; the first line's first indent is added to it. Never less than one unit. */
static litryn_result unbroken_all(builder *b, litryn_layout_unit *widths)
{
    const litryn_paragraph_optimizer_request *base = b->request;
    const litryn_paragraph_flow *flow = base->flow;
    /* Wider than any line: a line this wide refuses. */
    const litryn_layout_unit probe = INT64_C(1) << 46;
    size_t automatic = 0;
    for (size_t pi = 0; pi < b->breaks.paragraph_count; ++pi)
    {
        if (automatic < litryn_hyphenation_first_candidate(&b->hyphens, pi))
        {
            automatic = litryn_hyphenation_first_candidate(&b->hyphens, pi);
        }
        if (widths[pi] == 0)
        {
            continue;
        }
        b->request = base;
        if (base->settings_count)
        {
            b->active_request = *base;
            b->active_request.scoring = base->paragraph_scoring[pi];
            b->active_request.start_aligned = base->paragraph_start_aligned[pi];
            b->active_request.justify_last =
                base->paragraph_justify_last && base->paragraph_justify_last[pi];
            if (b->active_request.start_aligned)
            {
                b->active_request.spacing_policy = NULL;
            }
            if (!base->paragraph_fitting[pi])
            {
                b->active_request.fitting = NULL;
            }
            b->request = &b->active_request;
        }
        b->report.paragraph = pi;
        b->paragraph_indent = flow ? litryn_paragraph_flow_indent(flow, pi) : 0;
        b->cap_lines = 0;
        b->first_end = SIZE_MAX;
        b->first_indent = flow ? litryn_paragraph_flow_line_indent(flow, pi, 0) : 0;
        b->split_lanes = 0;
        b->span_measure = 0;
        b->body_measure = b->first_measure = b->search_measure = b->following_measure = probe;
        size_t at = automatic;
        TRY(collect(b, pi, &at));
        const candidate *cs = b->candidates.data;
        size_t start = b->breaks.paragraphs[pi].logical_start;
        litryn_layout_unit widest = 1;
        bool first = true;
        for (size_t ci = 0; ci < b->candidates.length; ++ci)
        {
            const candidate *c = &cs[ci];
            if (!c->mandatory)
            {
                continue;
            }
            evaluated e;
            TRY(litryn_optimizer_evaluate_measure(b, c, start, NULL, probe, probe, 0, &e));
            litryn_result status = e.usable && e.count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            for (size_t k = 0; status == LITRYN_OK && k < e.count; ++k)
            {
                const litryn_layout_unit target =
                    b->request->fitting ? e.facts[k].target_advance : e.lines[k].max_inline_advance;
                const litryn_layout_unit natural = e.facts[k].effective_natural_advance;
                const litryn_layout_unit gain = target - probe;
                if (natural >= probe || gain <= -probe || gain >= probe)
                {
                    status = LITRYN_ERROR_LIMIT;
                    break;
                }
                litryn_layout_unit width = natural - gain;
                if (first && !k)
                {
                    width += b->first_indent;
                }
                widest = width > widest ? width : widest;
            }
            litryn_compose_prefix_destroy(e.composed.prefix);
            TRY(status);
            first = false;
            start = c->line.consumed_boundary;
        }
        widths[pi] = widest;
    }
    b->request = base;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_build_common(litryn_allocator allocator,
                                            const litryn_paragraph_optimizer_request *request,
                                            const litryn_paragraph_interactive_options *options,
                                            bool interactive, litryn_optimizer_segment_fn segment,
                                            litryn_paragraph_optimizer_report *out,
                                            size_t *first_lines, litryn_layout_unit *unbroken)
{
    /* A probe (first lines or unbroken widths) builds no index and no plan. */
    const bool probe = first_lines || unbroken;
    if (!litryn_allocator_is_valid(allocator) || !request || !request->linebreak ||
        !request->hyphenation || request->max_inline_advance <= 0 || !out ||
        (request->line_measure_count && !request->line_measures) ||
        (request->flow &&
         (request->line_measure_count || !request->flow->vertical ||
          (request->flow->region_count && !request->flow->regions) ||
          (request->flow->spacing_count && !request->flow->spacing && !request->flow->setup_at))) ||
        (request->reuse &&
         (!interactive || !request->reuse_identity || !request->reuse_identity_length ||
          request->reuse_identity_length > 4096)) ||
        (request->start_aligned &&
         (request->spacing_policy || request->expansion_policy || request->tracking_policy)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < request->line_measure_count; ++i)
    {
        if (request->line_measures[i] <= 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (request->flow)
    {
        const litryn_paragraph_flow *flow = request->flow;
        /* A flow's setup records are checked where they are made (litryn_paragraph_setup_check):
         * its arrays are checked here. */
        const bool arrays = !flow->setup_at;
        if ((arrays && ((flow->composer_count != 0) != (flow->line_oriented != NULL) ||
                        (flow->break_count != 0) != (flow->break_before != NULL) ||
                        (flow->keep_count != 0) != (flow->keeps != NULL))) ||
            (flow->start_region_count != 0) != (flow->start_regions != NULL) ||
            (!flow->region_count && flow->region_starts) || flow->identity_words > 512 ||
            (flow->setup_at ? flow->identity_words > LITRYN_PARAGRAPH_SETUP_WORDS ||
                                  flow->paragraph_identity ||
                                  (flow->identity_words != 0) != (flow->identity_count != 0)
             : flow->identity_words
                 ? !flow->paragraph_identity || !flow->identity_count ||
                       flow->identity_count > SIZE_MAX / flow->identity_words
                 : flow->paragraph_identity != NULL || flow->identity_count != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < flow->region_count; ++i)
        {
            if (flow->regions[i].measure <= 0 || flow->regions[i].extent <= 0 ||
                (flow->region_starts && (flow->region_starts[i] & ~15u)) ||
                (flow->balance && (flow->balance[i] & ~3u || flow->balance[i] == 2)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* Objects at a column's edge, placed in plain columns (text layout refuses the rest). */
        if ((arrays && (flow->anchor_count != 0) != (flow->anchors != NULL)) ||
            (flow->anchor_count &&
             (flow->note_count || LITRYN_FLOW_HAS(flow, row_roles, LITRYN_FLOW_HAS_ROW_ROLES) ||
              flow->split_count || flow->span_count || flow->grid_count || flow->balance ||
              flow->first_kinds)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->anchor_count; ++i)
        {
            if (flow->anchors[i] > LITRYN_FLOW_ANCHOR_BOTTOM)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* Text wrap: blocks ascending by region, each reaching an edge, in plain text and
         * footnotes only; and shaped frames' regions (litryn_paragraph_flow.shaped), which ask
         * their room. */
        bool shaped = false;
        bool unshaped_along = false;
        for (size_t i = 0; flow->shaped && i < flow->region_count; ++i)
        {
            shaped |= flow->shaped[i] != 0;
            unshaped_along |= flow->along && flow->along[i] && !flow->shaped[i];
        }
        if ((flow->wrap_count != 0) != (flow->wraps != NULL) || (shaped && !flow->room) ||
            (flow->along && !flow->shaped) || unshaped_along ||
            ((flow->wrap_count || shaped) &&
             (flow->cell_count || flow->split_count || flow->span_count || flow->grid_count ||
              flow->balance || flow->cap_count || flow->first_line_count || flow->first_kinds)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < flow->wrap_count; ++i)
        {
            const litryn_paragraph_wrap *w = &flow->wraps[i];
            if (w->region >= flow->region_count || (i && w->region < flow->wraps[i - 1].region) ||
                w->top >= w->bottom || w->left < 0 || w->left >= w->right ||
                w->right > flow->regions[w->region].measure)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* A first baseline (first_kinds): a kind each region, offsets within an inch's 2^20. */
        if ((flow->first_kinds != NULL) != (flow->first_count != 0) ||
            (flow->first_kinds &&
             (!flow->first_lengths || (!flow->first_metrics && !flow->setup_at))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; flow->first_kinds && i < flow->region_count; ++i)
        {
            if (flow->first_kinds[i] > LITRYN_FLOW_FIRST_LENGTH || flow->first_lengths[i] < 0 ||
                flow->first_lengths[i] > (INT64_C(1) << 52))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t i = 0; arrays && flow->first_kinds && i < 3 * flow->first_count; ++i)
        {
            if (flow->first_metrics[i] < 0 || flow->first_metrics[i] > (INT64_C(1) << 52))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* First floors (first_floors): one a paragraph, within an inch's 2^20 (negative: none). */
        if (arrays && (flow->first_floors != NULL) != (flow->floor_count != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->floor_count; ++i)
        {
            if (flow->first_floors[i] > (INT64_C(1) << 52))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if ((flow->kept_before && !flow->spacing_count) ||
            (arrays && (flow->grid_count != 0) != (flow->grid_align != NULL)) ||
            (flow->grid_count &&
             (flow->grid_increment <= 0 || flow->grid_start < 0 || flow->grid_tolerance < 0)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->spacing_count; ++i)
        {
            const litryn_paragraph_block_space space = litryn_paragraph_flow_spacing(flow, i);
            const litryn_layout_unit kept = litryn_paragraph_flow_kept_before(flow, i);
            if (space.before < 0 || space.after < 0 || kept < 0 || kept > space.before)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (arrays && ((flow->cap_count && (!flow->cap_lines || !flow->cap_widths ||
                                            !flow->cap_pitches || !flow->cap_ends)) ||
                       (flow->first_line_count && !flow->first_line_ends)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->cap_count; ++i)
        {
            const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(flow, i);
            if (cap.lines > 10 || (cap.lines && (cap.width <= 0 || cap.pitch <= 0)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* A first indent never reaches before the region, and an end indent is part of the
         * indent; a drop cap's paragraph takes no first indent. */
        if (flow->line_indents && !flow->indent_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && flow->line_indents && i < flow->indent_count; ++i)
        {
            const litryn_layout_unit first = flow->line_indents[2 * i];
            const litryn_layout_unit end = flow->line_indents[2 * i + 1];
            if (end < 0 || end > flow->indents[i] || first > INT64_MAX - flow->indents[i] ||
                flow->indents[i] + first < 0 ||
                (first && litryn_paragraph_flow_cap_at(flow, i).lines))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (arrays && flow->split_count && (!flow->split_lanes || !flow->split_measures))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->split_count; ++i)
        {
            const unsigned lanes = flow->split_lanes[i];
            if (lanes == 1 || (lanes && flow->split_measures[i] <= 0) ||
                (lanes && litryn_paragraph_flow_cap_at(flow, i).lines) ||
                (lanes && litryn_paragraph_flow_cell(flow, i) &&
                 litryn_paragraph_flow_cell_measure(flow, i)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        /* A table needs its keep chain and spacing (litryn_paragraph_flow.cells). */
        if ((flow->cell_count && ((arrays && (!flow->cells || !flow->row_heights)) ||
                                  !flow->keep_count || flow->cell_count != flow->keep_count)) ||
            ((LITRYN_FLOW_HAS(flow, row_roles, LITRYN_FLOW_HAS_ROW_ROLES) ||
              LITRYN_FLOW_HAS(flow, row_spans, LITRYN_FLOW_HAS_ROW_SPANS) ||
              LITRYN_FLOW_HAS(flow, table_spaces, LITRYN_FLOW_HAS_TABLE_SPACES)) &&
             !flow->cell_count))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; arrays && i < flow->cell_count; ++i)
        {
            if ((flow->cells[i] && flow->cells[i] < LITRYN_FLOW_CELL_TOP) ||
                flow->row_heights[i] < 0 ||
                (flow->table_spaces &&
                 (flow->table_spaces[2 * i] < 0 || flow->table_spaces[2 * i + 1] < 0)) ||
                ((flow->cells[i] & LITRYN_FLOW_ROW_OPENS) &&
                 !(flow->cells[i] & LITRYN_FLOW_CELL_OPENS)) ||
                (flow->row_roles && flow->row_roles[i] > LITRYN_FLOW_ROW_FOOTER))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_paragraph_optimizer_request effective = *request;
    builder b = {.request = request,
                 .pass = LITRYN_OPTIMIZER_PASS_ANY,
                 .interactive = interactive,
                 .options = options ? *options : (litryn_paragraph_interactive_options){0},
                 .intrinsic = options ? options->spacing_intrinsic : NULL,
                 .intrinsic_user = options ? options->spacing_intrinsic_user : NULL,
                 .report = {.paragraph = SIZE_MAX, .line_start = SIZE_MAX, .boundary = SIZE_MAX}};
    TRY(litryn_linebreak_get(request->linebreak, &b.breaks));
    b.caller_floors = request->flow && request->flow->start_region_count;
    if (request->settings_count)
    {
        if (request->settings_count != b.breaks.paragraph_count || !request->paragraph_scoring ||
            !request->paragraph_start_aligned || !request->paragraph_fitting)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (request->paragraph_scoring || request->paragraph_start_aligned ||
             request->paragraph_fitting || request->paragraph_justify_last)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->spacing_count &&
        request->flow->spacing_count != b.breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->split_count &&
        request->flow->split_count != b.breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->identity_count &&
        request->flow->identity_count != b.breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->anchor_count &&
        request->flow->anchor_count != b.breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->composer_count &&
        request->flow->composer_count != b.breaks.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->flow && request->flow->break_count)
    {
        if (request->flow->break_count != b.breaks.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; !request->flow->setup_at && i < request->flow->break_count; ++i)
        {
            if (request->flow->break_before[i] > 5)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (request->flow && request->flow->start_region_count)
    {
        if (request->flow->start_region_count != b.breaks.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < request->flow->start_region_count; ++i)
        {
            if (request->flow->start_regions[i] > request->flow->region_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    litryn_paragraph_flow resolved_flow = {0};
    if (request->flow && request->flow->keep_count)
    {
        if (request->flow->keep_count != b.breaks.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; !request->flow->setup_at && i < request->flow->keep_count; ++i)
        {
            if (litryn_paragraph_flow_keep(request->flow, i).minimum_before > 8 ||
                litryn_paragraph_flow_keep(request->flow, i).minimum_after > 8)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        resolved_flow = *request->flow;
        effective = *request;
        effective.flow = &resolved_flow;
        request = &effective;
        b.request = request;
    }
    if (request->flow && request->flow->span_count)
    {
        /* Spans make their bands in the builder's own flow (litryn_optimizer_bands_begin). */
        if (request->flow->span_count != b.breaks.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (request->flow != &resolved_flow)
        {
            resolved_flow = *request->flow;
            effective = *request;
            effective.flow = &resolved_flow;
            request = &effective;
            b.request = request;
        }
    }
    for (size_t i = 0; request->flow && i < request->flow->region_count; ++i)
    {
        const litryn_layout_unit measure = request->flow->regions[i].measure;
        b.narrowest = !b.narrowest || measure < b.narrowest ? measure : b.narrowest;
    }
    if (interactive && request->flow && request->flow->region_count)
    {
        const litryn_paragraph_flow *flow = request->flow;
        /* A wrap gives a line a measure by its place: no uniform route. */
        b.uniform_flow = !flow->wrap_count;
        for (size_t i = 0; flow->shaped && i < flow->region_count; ++i)
        {
            b.uniform_flow &= !flow->shaped[i]; /* A shaped frame's lines too. */
        }
        for (size_t i = 1; i < flow->region_count; ++i)
        {
            b.uniform_flow &= flow->regions[i].measure == flow->regions[0].measure;
        }
        if (b.uniform_flow && request->max_inline_advance != flow->regions[0].measure)
        {
            if (request != &effective)
            {
                effective = *request;
                request = &effective;
                b.request = request;
            }
            effective.max_inline_advance = flow->regions[0].measure;
        }
    }
    /* Unequal measures, or a drop cap, whose lines have their own (cap_lines). */
    b.indexed_flow = request->flow && !b.uniform_flow;
    b.indexed_flow |= request->flow && request->flow->setup_at && request->flow->setup_indexed;
    for (size_t i = 0; request->flow && !request->flow->setup_at && i < request->flow->cap_count &&
                       !b.indexed_flow;
         ++i)
    {
        b.indexed_flow = litryn_paragraph_flow_cap_at(request->flow, i).lines != 0;
    }
    /* And a forced first line (first_line_ends), whose paragraph the exact search places. */
    for (size_t i = 0; request->flow && !request->flow->setup_at &&
                       i < request->flow->first_line_count && !b.indexed_flow;
         ++i)
    {
        b.indexed_flow = litryn_paragraph_flow_first_line_end(request->flow, i) != SIZE_MAX;
    }
    b.line_flow = request->flow && !request->flow->composer_count && request->line_oriented;
    b.line_flow |= request->flow && request->flow->setup_at && request->flow->composer_count &&
                   request->flow->setup_line_oriented;
    for (size_t i = 0; request->flow && !request->flow->setup_at &&
                       i < request->flow->composer_count && !b.line_flow;
         ++i)
    {
        b.line_flow = request->flow->line_oriented[i];
    }
    TRY(litryn_hyphenation_get(request->hyphenation, &b.hyphens));
    if (b.hyphens.linebreak != request->linebreak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_typesetting_get(b.breaks.typesetting, &b.text));
    b.composition = (litryn_line_compose_request){.linebreak = request->linebreak,
                                                  .max_inline_advance = request->max_inline_advance,
                                                  .resolve_font = request->resolve_font,
                                                  .font_user = request->font_user,
                                                  .shape = request->shape,
                                                  .shape_user = request->shape_user,
                                                  .policy = request->discretionary_policy,
                                                  .policy_user = request->discretionary_user,
                                                  .desired = request->desired,
                                                  .desired_user = request->desired_user,
                                                  .reach = request->reuse_reach};
    TRY(litryn_allocate(allocator, sizeof(*b.result), _Alignof(litryn_paragraph_optimizer_result),
                        (void **)&b.result));
    *b.result = (litryn_paragraph_optimizer_result){.allocator = allocator,
                                                    .linebreak = request->linebreak,
                                                    .hyphenation = request->hyphenation};
    litryn_vector *vectors[] = {&b.result->paragraphs,
                                &b.result->lines,
                                &b.result->plan,
                                &b.candidates,
                                &b.states,
                                &b.reverse,
                                &b.forced,
                                &b.forced_plan,
                                &b.group_breaks,
                                &b.group_forced,
                                &b.group_plan,
                                &b.group_found,
                                &b.found,
                                &b.starts,
                                &b.spanning};
    const size_t sizes[] = {sizeof(litryn_paragraph_optimizer_paragraph),
                            sizeof(litryn_paragraph_optimizer_line),
                            sizeof(litryn_line_plan_line),
                            sizeof(candidate),
                            sizeof(state),
                            sizeof(size_t),
                            sizeof(size_t),
                            sizeof(litryn_line_plan_line),
                            sizeof(litryn_optimizer_group_breaks),
                            sizeof(size_t),
                            sizeof(litryn_line_plan_line),
                            sizeof(litryn_optimizer_found),
                            sizeof(litryn_optimizer_found),
                            sizeof(size_t),
                            sizeof(litryn_optimizer_span)};
    const size_t aligns[] = {_Alignof(litryn_paragraph_optimizer_paragraph),
                             _Alignof(litryn_paragraph_optimizer_line),
                             _Alignof(litryn_line_plan_line),
                             _Alignof(candidate),
                             _Alignof(state),
                             _Alignof(size_t),
                             _Alignof(size_t),
                             _Alignof(litryn_line_plan_line),
                             _Alignof(litryn_optimizer_group_breaks),
                             _Alignof(size_t),
                             _Alignof(litryn_line_plan_line),
                             _Alignof(litryn_optimizer_found),
                             _Alignof(litryn_optimizer_found),
                             _Alignof(size_t),
                             _Alignof(litryn_optimizer_span)};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], aligns[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_vector_init(&b.result->fast_lines, allocator, sizeof(bool), _Alignof(bool));
    }
    if (status == LITRYN_OK && request->tracking_policy)
    {
        status = litryn_vector_init(&b.result->tracking_lines, allocator,
                                    sizeof(litryn_paragraph_tracking_line),
                                    _Alignof(litryn_paragraph_tracking_line));
    }
    if (status == LITRYN_OK && request->expansion_policy)
    {
        status = litryn_vector_init(&b.result->expansion_lines, allocator,
                                    sizeof(litryn_paragraph_expansion_line),
                                    _Alignof(litryn_paragraph_expansion_line));
    }
    if (status == LITRYN_OK && request->expansion_policy)
    {
        status =
            litryn_vector_init(&b.result->expansion_ranges, allocator,
                               sizeof(litryn_optimizer_range), _Alignof(litryn_optimizer_range));
    }
    if (status == LITRYN_OK && resolved_flow.keep_count)
    {
        status = litryn_vector_init(&b.floors, allocator, sizeof(size_t), _Alignof(size_t));
        for (size_t i = 0; status == LITRYN_OK && i < b.breaks.paragraph_count; ++i)
        {
            const size_t floor =
                resolved_flow.start_region_count ? resolved_flow.start_regions[i] : 0;
            status = litryn_vector_append(&b.floors, &floor, 1);
        }
        resolved_flow.start_regions = b.floors.data;
        resolved_flow.start_region_count = b.floors.length;
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&b.floor_reason_store, allocator,
                                        sizeof(litryn_paragraph_keep_reason),
                                        _Alignof(litryn_paragraph_keep_reason));
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&b.floor_cause_store, allocator, sizeof(size_t),
                                        _Alignof(size_t));
        }
        for (size_t i = 0; status == LITRYN_OK && i < b.breaks.paragraph_count; ++i)
        {
            const litryn_paragraph_keep_reason none = LITRYN_PARAGRAPH_KEEP_NONE;
            status = litryn_vector_append(&b.floor_reason_store, &none, 1);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&b.floor_cause_store, &i, 1);
            }
        }
        b.floor_reasons = b.floor_reason_store.data;
        b.floor_causes = b.floor_cause_store.data;
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&b.cuts, allocator, sizeof(litryn_optimizer_cut),
                                        _Alignof(litryn_optimizer_cut));
        }
        const litryn_optimizer_cut none = {.line = SIZE_MAX};
        for (size_t i = 0; status == LITRYN_OK && i < b.breaks.paragraph_count; ++i)
        {
            status = litryn_vector_append(&b.cuts, &none, 1);
        }
    }
    if (status == LITRYN_OK && request->flow &&
        (request->flow->balance || request->flow->span_count))
    {
        status = litryn_vector_init(&b.entries, allocator, sizeof(litryn_optimizer_cursor),
                                    _Alignof(litryn_optimizer_cursor));
        const litryn_optimizer_cursor none = {0};
        for (size_t i = 0; status == LITRYN_OK && i < b.breaks.paragraph_count; ++i)
        {
            status = litryn_vector_append(&b.entries, &none, 1);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_optimizer_bands_begin(&b);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_optimizer_notes_begin(&b);
    }
    if (status == LITRYN_OK)
    {
        litryn_line_compose_request search = b.composition;
        if (interactive)
        {
            search.resolve_font = request->resolve_font ? search_font : NULL;
            search.shape = request->shape ? search_shape : NULL;
            search.policy = request->discretionary_policy ? search_policy : NULL;
            search.font_user = search.shape_user = search.policy_user = &b;
        }
        /* With a store holding plans most paragraphs take theirs and are never searched; an empty
         * one gives none, and every paragraph is searched as without it. */
        search.lazy_engine =
            request->reuse != NULL && !probe && litryn_paragraph_reuse_holds(request->reuse);
        status = litryn_compose_evaluator_create(allocator, &search, &b.evaluator);
    }
    if (status == LITRYN_OK && first_lines)
    {
        /* First lines alone (litryn_paragraph_optimizer_first_lines): no index, no plan. */
        status = first_fit_all(&b, first_lines);
    }
    else if (status == LITRYN_OK && unbroken)
    {
        /* Unbroken widths alone (litryn_paragraph_optimizer_unbroken_widths), likewise. */
        status = unbroken_all(&b, unbroken);
    }
    else if (status == LITRYN_OK)
    {
        status = interactive ? litryn_optimizer_fast_create(&b) : LITRYN_OK;
    }
    if (b.fast && request->flow && b.indexed_flow)
    {
        const litryn_paragraph_flow *flow = request->flow;
        b.has_stable_region = true;
        b.stable_region = flow->region_count - 1;
        while (b.stable_region > 0 && flow->regions[b.stable_region - 1].measure ==
                                          flow->regions[flow->region_count - 1].measure)
        {
            --b.stable_region;
        }
        /* A line's measure there follows its place in a region holding a wrap. */
        if (flow->wrap_count && flow->wraps[flow->wrap_count - 1].region + 1 > b.stable_region)
        {
            b.stable_region = flow->wraps[flow->wrap_count - 1].region + 1;
        }
        for (size_t i = flow->region_count; flow->shaped && i > b.stable_region; --i)
        {
            if (flow->shaped[i - 1])
            {
                b.stable_region = i; /* Past the last shaped region. */
                break;
            }
        }
    }
    if (status == LITRYN_OK && b.report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && !probe)
    {
        status = litryn_optimizer_reuse_begin(&b);
        if (status == LITRYN_OK)
        {
            const litryn_paragraph_optimizer_request *base = b.request;
            status = build(&b, segment);
            b.request = base;
        }
    }
    observe(&b, 4, SIZE_MAX);
    if (status == LITRYN_OK && b.report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && !probe)
    {
        status = litryn_optimizer_reuse_seal(&b);
        b.report.held = b.request->hold && litryn_optimizer_lines_held(&b);
        b.report.flow_measure = b.uniform_flow ? b.request->flow->regions[0].measure : 0;
    }
    if (!probe)
    {
        litryn_optimizer_reuse_finish(&b, status == LITRYN_OK &&
                                              b.report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY);
    }
    if (b.kept_map)
    {
        litryn_deallocate(b.result->allocator, b.kept_map,
                          b.breaks.paragraph_count * sizeof(size_t), _Alignof(size_t));
    }
    litryn_optimizer_clear_states(&b);
    litryn_vector_destroy(&b.candidates);
    litryn_vector_destroy(&b.states);
    litryn_vector_destroy(&b.reverse);
    litryn_vector_destroy(&b.forced);
    litryn_vector_destroy(&b.forced_plan);
    group_breaks_clear(&b);
    litryn_vector_destroy(&b.group_breaks);
    litryn_vector_destroy(&b.group_forced);
    litryn_vector_destroy(&b.group_plan);
    litryn_vector_destroy(&b.group_found);
    litryn_vector_destroy(&b.found);
    litryn_optimizer_resume_let_go(b.paragraph_resume);
    litryn_vector_destroy(&b.starts);
    litryn_vector_destroy(&b.spanning);
    litryn_vector_destroy(&b.floors);
    litryn_vector_destroy(&b.cuts);
    litryn_vector_destroy(&b.entries);
    litryn_vector_destroy(&b.band_frames);
    litryn_vector_destroy(&b.band_starts);
    litryn_vector_destroy(&b.band_balance);
    litryn_vector_destroy(&b.note_heights);
    litryn_vector_destroy(&b.note_first);
    litryn_vector_destroy(&b.note_joins);
    litryn_vector_destroy(&b.floor_reason_store);
    litryn_vector_destroy(&b.floor_cause_store);
    litryn_compose_evaluator_destroy(b.evaluator);
    litryn_optimizer_fast_destroy(&b);
    if (status != LITRYN_OK || b.report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY || probe)
    {
        litryn_paragraph_optimizer_destroy(b.result);
        b.report.result = NULL;
    }
    else
    {
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        b.report.splice = b.splice;
        if (b.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN)
        {
            b.report.splice_count = b.splice_paragraphs[0];
            b.report.splice_was = b.splice_paragraphs[1];
            b.report.splice_lines = b.splice_lines[1] - b.splice_lines[0];
            b.report.splice_lines_was = b.splice_lines[2];
        }
        *out = b.report;
    }
    return status;
}

void litryn_paragraph_optimizer_destroy(litryn_paragraph_optimizer_result *r)
{
    if (!r)
    {
        return;
    }
    litryn_tracking_destroy(r->tracking);
    litryn_vector_destroy(&r->tracking_lines);
    litryn_font_expansion_destroy(r->expansion);
    litryn_vector_destroy(&r->expansion_lines);
    litryn_vector_destroy(&r->expansion_ranges);
    litryn_justification_destroy(r->justification);
    litryn_line_compose_destroy(r->composition);
    litryn_vector_destroy(&r->paragraphs);
    litryn_vector_destroy(&r->lines);
    litryn_vector_destroy(&r->plan);
    litryn_vector_destroy(&r->fast_lines);
    litryn_vector_destroy(&r->regions);
    litryn_vector_destroy(&r->bands);
    litryn_vector_destroy(&r->areas);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_paragraph_optimizer_result));
}

litryn_result litryn_paragraph_optimizer_get(const litryn_paragraph_optimizer_result *r,
                                             litryn_paragraph_optimizer_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_paragraph_optimizer_view){.linebreak = r->linebreak,
                                             .hyphenation = r->hyphenation,
                                             .paragraphs = r->paragraphs.data,
                                             .paragraph_count = r->paragraphs.length,
                                             .lines = r->lines.data,
                                             .line_count = r->lines.length,
                                             .composition = r->composition,
                                             .justification = r->justification,
                                             .expansion = r->expansion,
                                             .expansion_lines = r->expansion_lines.data,
                                             .expansion_line_count = r->expansion_lines.length,
                                             .tracking = r->tracking,
                                             .tracking_lines = r->tracking_lines.data,
                                             .tracking_line_count = r->tracking_lines.length,
                                             .balance = r->balance,
                                             .regions = r->regions.data,
                                             .bands = r->bands.data,
                                             .region_count = r->bands.length,
                                             .areas = r->areas.data,
                                             .area_count = r->areas.length};
    return LITRYN_OK;
}

litryn_justification_request litryn_optimizer_spacing_request(const litryn_optimizer_builder *b,
                                                              const litryn_line_compose_result *c)
{
    return (litryn_justification_request){
        .composition = c,
        .policy = b->request->spacing_policy,
        .policy_user = b->request->spacing_user,
        .fitting = b->request->fitting,
        .fitting_user = b->request->fitting_user,
        .start_aligned = b->request->start_aligned,
        .justify_last = b->request->justify_last,
        .paragraph_justify_last = b->request->paragraph_justify_last,
        .paragraph_start_aligned = b->request->paragraph_start_aligned,
        .paragraph_fitting = b->request->paragraph_fitting,
        .paragraph_count = b->request->settings_count};
}

litryn_result litryn_paragraph_optimizer_first_lines(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, size_t *ends)
{
    if (!ends)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_optimizer_report report;
    return litryn_optimizer_build_common(allocator, request, options, true, NULL, &report, ends,
                                         NULL);
}

litryn_result litryn_paragraph_optimizer_unbroken_widths(
    litryn_allocator allocator, const litryn_paragraph_optimizer_request *request,
    const litryn_paragraph_interactive_options *options, litryn_layout_unit *widths)
{
    if (!widths)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_optimizer_report report;
    return litryn_optimizer_build_common(allocator, request, options, true, NULL, &report, NULL,
                                         widths);
}

bool litryn_paragraph_setup_check(const litryn_paragraph_setup *setup)
{
    const litryn_layout_unit most = INT64_C(1) << 52;
    const litryn_paragraph_setup *p = setup;
    if (!p || p->space.before < 0 || p->space.after < 0 || p->kept_before < 0 ||
        p->kept_before > p->space.before || p->cap.lines > 10 ||
        (p->cap.lines ? p->cap.width <= 0 || p->cap.pitch <= 0
                      : p->cap.width || p->cap.pitch || p->cap.end) ||
        p->first_floor > most || p->keep.minimum_before > 8 || p->keep.minimum_after > 8 ||
        p->break_before > 5 || p->anchor > LITRYN_FLOW_ANCHOR_BOTTOM)
    {
        return false;
    }
    for (size_t k = 0; k < 3; ++k)
    {
        if (p->first_metrics[k] < 0 || p->first_metrics[k] > most)
        {
            return false;
        }
    }
    /* Indents: an end one within the indent, a first one reaching no further back than it, none
     * with a cap; lanes; a cell; columns spanned. */
    const litryn_layout_unit first = p->line_indents[0];
    const litryn_layout_unit end = p->line_indents[1];
    const unsigned lanes = p->split_lanes;
    return end >= 0 && end <= p->indent && first <= INT64_MAX - p->indent &&
           p->indent + first >= 0 && !(first && p->cap.lines) && lanes != 1 &&
           !(lanes && (p->split_measure <= 0 || p->cap.lines || (p->cell && p->cell_measure))) &&
           !(p->cell && p->cell < LITRYN_FLOW_CELL_TOP) && p->row_height >= 0 &&
           p->table_spaces[0] >= 0 && p->table_spaces[1] >= 0 &&
           !((p->cell & LITRYN_FLOW_ROW_OPENS) && !(p->cell & LITRYN_FLOW_CELL_OPENS)) &&
           p->row_role <= LITRYN_FLOW_ROW_FOOTER && p->span_columns != 1 &&
           !(p->span_columns > 1 && (p->span_measure <= 0 || lanes));
}
