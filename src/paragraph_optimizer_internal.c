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

/* Whether a state at the cursor has one future wherever it stands from there on (builder.seen). */
static bool stands_alike(const builder *b, const litryn_optimizer_cursor *at)
{
    return b->seen != SIZE_MAX && !b->apart && at->region >= b->stable_region;
}

/* The furthest place a path the state stands for could stand at. */
static litryn_paragraph_depth furthest_of(const state *s)
{
    const litryn_paragraph_depth own = {.region = s->cursor.region, .end = s->cursor.used};
    return s->merged ? litryn_optimizer_deeper(s->furthest, own) : own;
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

/* Puts `value` in the place of a state it is better than. */
static litryn_result supersede(state *old, const state *value)
{
    TRY(litryn_compose_prefix_retain(value->prefix));
    litryn_compose_prefix_destroy(old->prefix);
    *old = *value;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_admit(builder *b, candidate *c, const state *value)
{
    state *states = b->states.data;
    size_t placements = 0; /* The states alike but for where in its region they stand, */
    size_t worst = 0;      /* and the worst of them. */
    for (size_t i = c->first_state; i < c->first_state + c->state_count; ++i)
    {
        state *old = &states[i];
        /* A paragraph set free has no line- or cursor-dependent future. A drop cap's lines have
         * their own measures: past them, line counts part no future. */
        const bool anywhere = b->relaxed || b->free_measure ||
                              (stands_alike(b, &old->cursor) && stands_alike(b, &value->cursor));
        const bool beside_cap = old->lines < b->cap_lines || value->lines < b->cap_lines;
        const bool placed = b->request->flow && !b->forced_capture && !anywhere;
        const bool counted = b->request->line_measure_count || placed || beside_cap;
        const bool elsewhere = anywhere && !b->relaxed && !b->free_measure &&
                               !litryn_optimizer_same_cursor(&old->cursor, &value->cursor);
        /* Beside footnotes a state merges into one elsewhere only if that is strictly better
         * before the cursor is compared (litryn_optimizer_better): a suffix adds the same to both
         * there, but a carry can leave a cursor first in that order behind later. */
        const bool tied = elsewhere && b->request->flow->note_count &&
                          old->overflow == value->overflow && old->score == value->score &&
                          old->parts == value->parts && old->automatic == value->automatic &&
                          old->discretionaries == value->discretionaries &&
                          old->lines == value->lines;
        if (old->fitness != value->fitness || old->discretionary != value->discretionary ||
            old->hyphens != value->hyphens || (counted && old->lines != value->lines))
        {
            continue;
        }
        if (tied || (placed && !litryn_optimizer_same_cursor(&old->cursor, &value->cursor)))
        {
            if (old->cursor.region == value->cursor.region &&
                litryn_compose_prefix_equal(old->prefix, value->prefix) &&
                (!placements++ || litryn_optimizer_better(b, &states[worst], old)))
            {
                worst = i;
            }
            continue;
        }
        ++b->report.work.prefix_comparisons;
        if (!litryn_compose_prefix_equal(old->prefix, value->prefix))
        {
            continue;
        }
        ++b->report.work.merged_states;
        const bool merged = elsewhere || old->merged || value->merged;
        const litryn_paragraph_depth furthest =
            merged ? litryn_optimizer_deeper(furthest_of(old), furthest_of(value)) : old->furthest;
        if (litryn_optimizer_better(b, value, old))
        {
            TRY(supersede(old, value));
        }
        old->merged = merged;
        old->furthest = furthest;
        b->admitted = i;
        return LITRYN_OK;
    }
    if (placements >= LITRYN_OPTIMIZER_PLACEMENTS)
    {
        ++b->report.interactive.placements_dropped;
        return litryn_optimizer_better(b, value, &states[worst]) ? supersede(&states[worst], value)
                                                                 : LITRYN_OK;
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
        const bool stable = b->free_measure || stands_alike(b, &states[i].cursor);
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
 * cursor (never a paragraph's set free); negative where a comes first. */
static int state_order(const builder *b, const state *p, const state *value)
{
    return p->fitness != value->fitness               ? (p->fitness < value->fitness ? -1 : 1)
           : p->discretionary != value->discretionary ? (value->discretionary ? -1 : 1)
           : p->hyphens != value->hyphens             ? (p->hyphens < value->hyphens ? -1 : 1)
           : p->lines != value->lines                 ? (p->lines < value->lines ? -1 : 1)
           : b->free_measure                          ? 0
           : p->cursor.region != value->cursor.region
               ? (p->cursor.region < value->cursor.region ? -1 : 1)
           : p->cursor.used != value->cursor.used ? (p->cursor.used < value->cursor.used ? -1 : 1)
           : p->cursor.area != value->cursor.area ? (p->cursor.area < value->cursor.area ? -1 : 1)
           : p->cursor.pending != value->cursor.pending
               ? (p->cursor.pending < value->cursor.pending ? -1 : 1)
           : p->cursor.row_next != value->cursor.row_next
               ? (p->cursor.row_next < value->cursor.row_next ? -1 : 1)
           : p->cursor.held != value->cursor.held ? (value->cursor.held ? -1 : 1)
           : p->cursor.run != value->cursor.run   ? (p->cursor.run < value->cursor.run ? -1 : 1)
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
        while (at > 0 && state_order(b, &group[at - 1], &value) > 0)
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
        if (litryn_typesetting_run_at(&b->text, mid).logical_start <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return 0;
    }
    const litryn_typesetting_run_view r_at = litryn_typesetting_run_at(&b->text, lo - 1);
    const litryn_typesetting_run_view *r = &r_at;
    return r->record->math_gap && at - r->logical_start < r->record->logical_length
               ? r->record->math_penalty
               : 0;
}

static litryn_result collect(builder *b, size_t paragraph, size_t *automatic_at)
{
    litryn_vector_clear(&b->candidates);
    b->break_range = litryn_linebreak_read(&b->breaks, &b->break_reader, paragraph);
    const litryn_linebreak_paragraph *p = &b->break_range;
    size_t base = p->first_opportunity;
    size_t end = base + p->opportunity_count;
    const size_t first_scalar = litryn_typesetting_paragraph_at(&b->text, paragraph).first_scalar;
    size_t scalar = first_scalar;
    /* The paragraph's automatic candidates, from *automatic_at on. */
    const bool present = paragraph < b->hyphens.paragraph_count;
    const litryn_hyphenation_paragraph current =
        present ? litryn_hyphenation_paragraph_at(&b->hyphens, paragraph)
                : (litryn_hyphenation_paragraph){0};
    const litryn_hyphenation_paragraph *hp = present ? &current : NULL;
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
            const litryn_u32 before = scalar > first_scalar
                                          ? litryn_typesetting_scalar_at(&b->text, scalar - 1).value
                                          : 0;
            c.authored = before == 0xad;
            c.hyphen_end = !c.mandatory && (before == 0x2d || before == 0x2010 || before == 0x2013);
            if (scalar > first_scalar &&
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
    else if (b->paragraph_indent || b->first_indent || b->split_lanes || b->span_measure ||
             b->free_measure)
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
    if (!litryn_optimizer_stands(b, summary, states[best].score, states[best].overflow))
    {
        b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_NO_FEASIBLE_BREAK_SEQUENCE;
        return LITRYN_OK;
    }
    *summary = states[best];
    summary->prefix = NULL;
    summary->taken = false;
    litryn_vector_clear(&b->reverse);
    for (size_t i = best; i != 0; i = litryn_optimizer_itself(states, states[i].predecessor))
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
/* Keep groups and trial selections are always in the active, writable
 * range. Only the test against the preceding region can cross its start. */
static const litryn_paragraph_optimizer_line *active_line(const builder *b, size_t i)
{
    const litryn_paragraph_optimizer_line *lines = b->result->lines.data;
    return &lines[litryn_optimizer_active_index(b->result, i)];
}

bool litryn_optimizer_kept_on(const builder *b, size_t pi)
{
    const litryn_paragraph_flow *f = b->request->flow;
    return f && f->keep_count && litryn_paragraph_flow_keep(f, pi).with_next &&
           pi + 1 != b->breaks.paragraph_count && pi + 1 != b->notes_from &&
           !litryn_optimizer_cut_of(b, pi).parts && litryn_optimizer_same_band(b, pi);
}

size_t litryn_optimizer_group_first(const builder *b, size_t pi)
{
    while (pi && litryn_optimizer_kept_on(b, pi - 1))
    {
        --pi;
    }
    return pi;
}

bool litryn_optimizer_may_part(const builder *b, size_t pi, size_t lines, size_t run)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const litryn_paragraph_keep keep = litryn_paragraph_flow_keep(f, pi);
    return run >= keep.minimum_before && (run == lines || run >= keep.minimum_after) &&
           lines >= litryn_paragraph_flow_cap_at(f, pi).lines &&
           (!pi || !litryn_optimizer_kept_on(b, pi - 1) ||
            lines >= litryn_paragraph_flow_keep(f, pi - 1).with_next);
}

/* Whether paragraph pi's run of lines [at, next), of its lines [first, end), is shorter than its
 * `orphans` (the first run, when lines follow) or `widows` (a later run) asks, in a region that
 * holds as many lines as the rule asks; a region holding fewer (a path's one, a short frame or
 * column) cannot keep it, and the rule does not apply there, nor to the widow after it, so a keep
 * never empties such a region or sets text overset. */
static litryn_paragraph_keep_reason run_short(const builder *b, size_t pi, size_t at, size_t next,
                                              size_t first, size_t end)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t region = active_line(b, at)->flow.region;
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
        !litryn_optimizer_region_holds(
            b, region, asked, active_line(b, at)->flow.above + active_line(b, at)->flow.below))
    {
        return LITRYN_PARAGRAPH_KEEP_NONE;
    }
    if (reason == LITRYN_PARAGRAPH_KEEP_WIDOWS)
    {
        /* A widow after a run whose region cannot keep that run's own rule: the region's size
         * made the split, which no keep moves. */
        size_t from = at - 1;
        while (from > first &&
               active_line(b, from - 1)->flow.region == active_line(b, at - 1)->flow.region)
        {
            --from;
        }
        const size_t before = from == first ? litryn_paragraph_flow_keep(f, pi).minimum_before
                                            : litryn_paragraph_flow_keep(f, pi).minimum_after;
        if (!litryn_optimizer_region_holds(b, active_line(b, from)->flow.region, before,
                                           active_line(b, from)->flow.above +
                                               active_line(b, from)->flow.below))
        {
            return LITRYN_PARAGRAPH_KEEP_NONE;
        }
    }
    return reason;
}

/* Whether a run of a keep group stands short, the group opening at the top of region `top`, with
 * the next no taller (SIZE_MAX: it does not): moved on, the group would stand so again, region
 * after region, each left empty. A balancing trial has other extents to try: there only a run in
 * that region stands, for widows the paragraph's first. */
static bool short_stands(const builder *b, size_t top, size_t region)
{
    return b->limited ? region == top : top != SIZE_MAX;
}

/* A widow's cut (litryn_optimizer_cut): the run before the widow's [from, at) gives the lines the
 * widow's run [at, next) lacks, when the paragraph may part above them and its cut moves earlier
 * than any it has. */
static litryn_optimizer_cut widow_cut(const builder *b, size_t pi,
                                      const litryn_paragraph_optimizer_paragraph *p, size_t at,
                                      size_t next)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (pi >= b->cuts.length || litryn_paragraph_flow_lanes(f, pi))
    {
        return LITRYN_OPTIMIZER_UNCUT;
    }
    const size_t missing = litryn_paragraph_flow_keep(f, pi).minimum_after - (next - at);
    size_t from = at - 1;
    while (from > p->first_line &&
           active_line(b, from - 1)->flow.region == active_line(b, at - 1)->flow.region)
    {
        --from;
    }
    const litryn_optimizer_cut had = ((const litryn_optimizer_cut *)b->cuts.data)[pi];
    const size_t line = at - p->first_line - missing;
    if (at - from <= missing || !litryn_optimizer_may_part(b, pi, line, at - from - missing) ||
        (had.line != SIZE_MAX && line >= had.line))
    {
        return LITRYN_OPTIMIZER_UNCUT;
    }
    litryn_optimizer_cut cut = had;
    cut.line = line;
    cut.region = active_line(b, at)->flow.region;
    return cut;
}

/* The region of the last line before the active group: its own, or, where held lines end there,
 * the walk's (litryn_optimizer_walk). */
size_t litryn_optimizer_line_region(const litryn_paragraph_optimizer_result *r, size_t line)
{
    size_t slot = line;
    return litryn_plan_ranges_held(&r->held_lines, line, &slot)
               ? r->held_region
               : ((const litryn_paragraph_optimizer_line *)r->lines.data)[slot].flow.region;
}

litryn_paragraph_keep_reason litryn_optimizer_keep_violation(builder *b, size_t first, size_t last,
                                                             size_t *cause,
                                                             litryn_optimizer_cut *cut)
{
    const litryn_paragraph_flow *f = b->request->flow;
    litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
    size_t preceding = SIZE_MAX;
    size_t kept = 0; /* The lines of this paragraph the preceding one keeps with it. */
    cut->line = SIZE_MAX;
    /* Whether the group opens at its region's top, where moving it on gains nothing; for orphans
     * and widows, that region unless the next is taller (a page added after it is as tall). */
    bool top = false;
    size_t top_region = SIZE_MAX;
    for (size_t pi = first; pi <= last; ++pi)
    {
        if (ps[pi - b->result->held_paragraphs.held].line_count)
        {
            const size_t at = ps[pi - b->result->held_paragraphs.held].first_line;
            const size_t region = active_line(b, at)->flow.region;
            top = !at || litryn_optimizer_line_region(b->result, at - 1) != region;
            if (top && region < f->region_count &&
                (region + 1 >= f->region_count ||
                 litryn_paragraph_flow_region(f, region + 1).extent <=
                     litryn_paragraph_flow_region(f, region).extent))
            {
                top_region = region;
            }
            break;
        }
    }
    for (size_t pi = first; pi <= last; ++pi)
    {
        ps[pi - b->result->held_paragraphs.held].unkept = LITRYN_PARAGRAPH_KEEP_NONE;
    }
    for (size_t pi = first; pi <= last; ++pi)
    {
        litryn_paragraph_optimizer_paragraph *p = &ps[pi - b->result->held_paragraphs.held];
        const bool cell = litryn_paragraph_flow_cell(f, pi) != 0;
        if (cell && pi >= b->overflow_row && p->line_count &&
            active_line(b, p->first_line)->flow.region < f->region_count)
        {
            /* A table's row reaches past its region's end (LANGUAGE §8). */
            *cause = b->overflow_row;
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
            if (preceding != active_line(b, at + k)->flow.region)
            {
                *cause = pi;
                return LITRYN_PARAGRAPH_KEEP_WITH_NEXT;
            }
        }
        while (at < end)
        {
            size_t next = at + 1;
            while (next < end &&
                   active_line(b, next)->flow.region == active_line(b, at)->flow.region)
            {
                ++next;
            }
            if (active_line(b, at)->flow.region < f->region_count)
            {
                *cause = pi;
                if (next < end && cell)
                {
                    return LITRYN_PARAGRAPH_KEEP_WITH_NEXT; /* A table's cell never splits. */
                }
                const litryn_paragraph_keep_reason short_run =
                    run_short(b, pi, at, next, p->first_line, end);
                if (short_run == LITRYN_PARAGRAPH_KEEP_ORPHANS)
                {
                    if (!short_stands(b, top_region, active_line(b, at)->flow.region))
                    {
                        return LITRYN_PARAGRAPH_KEEP_ORPHANS;
                    }
                    p->unkept = LITRYN_PARAGRAPH_KEEP_ORPHANS; /* Moved on, it would stand so. */
                }
                if (next < end && litryn_paragraph_flow_keep(f, pi).together && !top)
                {
                    return LITRYN_PARAGRAPH_KEEP_TOGETHER;
                }
                if (at == p->first_line && next < end &&
                    next - at < litryn_paragraph_flow_cap_at(f, pi).lines &&
                    !litryn_optimizer_cut_of(b, pi).split)
                {
                    return LITRYN_PARAGRAPH_KEEP_ORPHANS; /* Its drop cap's lines are split. */
                }
                if (short_run == LITRYN_PARAGRAPH_KEEP_WIDOWS)
                {
                    /* The run before it ends early, or the group moves on; at its region's top,
                     * with no lines to give, the widow stands. */
                    *cut = widow_cut(b, pi, p, at, next);
                    if (cut->line != SIZE_MAX ||
                        !short_stands(b, top_region, active_line(b, p->first_line)->flow.region))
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
        preceding = active_line(b, end - 1)->flow.region;
        kept = litryn_paragraph_flow_keep(f, pi).with_next;
    }
    return LITRYN_PARAGRAPH_KEEP_NONE;
}

/* One past the last paragraph with a cut, `last`'s at the least. */
static size_t cuts_past(const builder *b, size_t last)
{
    return b->cuts_past > last ? b->cuts_past : last + 1;
}

litryn_result litryn_optimizer_group_on(builder *b, size_t first, size_t line, size_t last,
                                        litryn_paragraph_keep_reason reason, size_t cause)
{
    const litryn_paragraph_flow *flow = b->request->flow;
    const size_t region = active_line(b, line)->flow.region;
    if (region >= flow->region_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t floor = region + 1;
    const unsigned transition = litryn_paragraph_flow_break(flow, first);
    while (transition > 1 && floor < flow->region_count &&
           (!flow->region_starts ||
            !(litryn_paragraph_flow_region_start(flow, floor) & (1u << (transition - 2)))))
    {
        ++floor;
    }
    ((size_t *)b->floors.data)[first] = floor;
    /* The group's cuts were where it stood, those made with more of it placed too. */
    const size_t past = cuts_past(b, last);
    for (size_t i = first; i < past; ++i)
    {
        ((litryn_optimizer_cut *)b->cuts.data)[i] = LITRYN_OPTIMIZER_UNCUT;
    }
    b->floor_reasons[first] = reason;
    b->floor_causes[first] = cause;
    return LITRYN_OK;
}

bool litryn_optimizer_group_gives(builder *b, const litryn_optimizer_group *g, size_t region,
                                  size_t last, size_t cause)
{
    const litryn_paragraph_flow *f = b->request->flow;
    if (region >= f->region_count ||
        (g->line && litryn_optimizer_line_region(b->result, g->line - 1) == region) ||
        litryn_optimizer_later_roomier(b, region))
    {
        return false;
    }
    litryn_optimizer_cursor at = g->cursor;
    while (at.region < region)
    {
        litryn_optimizer_next_region(b, &at);
    }
    if (at.area)
    {
        return false; /* It waits for the notes carried there. */
    }
    /* What fails there: a paragraph, or a table's row whole. */
    size_t unit = cause;
    while (unit > g->paragraph && litryn_paragraph_flow_cell(f, unit) &&
           !(litryn_paragraph_flow_cell(f, unit) & LITRYN_FLOW_ROW_OPENS))
    {
        --unit;
    }
    /* Footer rows part from the row above them before they do from each other. */
    size_t foot = unit;
    while (foot > g->paragraph &&
           !(litryn_paragraph_flow_cell(f, foot) & LITRYN_FLOW_TABLE_OPENS) &&
           litryn_paragraph_flow_row_role(f, foot) == LITRYN_FLOW_ROW_FOOTER &&
           litryn_paragraph_flow_row_role(f, foot - 1) == LITRYN_FLOW_ROW_FOOTER)
    {
        --foot;
    }
    unit = foot > g->paragraph ? foot : unit;
    litryn_optimizer_cut *cuts = b->cuts.data;
    const size_t again = litryn_optimizer_rows_again(b, g->paragraph, unit);
    const bool cell = litryn_paragraph_flow_cell(f, unit) != 0;
    if (again == SIZE_MAX && unit == g->paragraph &&
        (cell ? cuts[unit].over == region
              : cuts[unit].split || !litryn_paragraph_flow_cap_at(f, unit).lines))
    {
        return false; /* It asks nothing more. */
    }
    const size_t past = cuts_past(b, last);
    for (size_t i = g->paragraph; i < past; ++i)
    {
        cuts[i].line = cuts[i].notes = SIZE_MAX; /* They were for where it stood. */
        cuts[i].region = 0;
    }
    b->cuts_past = past;
    if (again != SIZE_MAX)
    {
        cuts[again].bare = true;
    }
    else if (unit > g->paragraph)
    {
        cuts[unit - 1].parts = true;
        for (size_t i = unit; i < past; ++i)
        {
            cuts[i] = LITRYN_OPTIMIZER_UNCUT; /* It opens a group elsewhere. */
        }
    }
    else if (!cell)
    {
        cuts[unit].split = true;
    }
    for (size_t i = unit; cell && again == SIZE_MAX && unit == g->paragraph; ++i)
    {
        cuts[i].over = region;
        if (litryn_paragraph_flow_cell(f, i) & LITRYN_FLOW_ROW_CLOSES)
        {
            break;
        }
    }
    return true;
}

/* Whether the keep group's paragraph `last`, just placed, or the table's row it closes, stands in
 * another region than what is before it in the group, or past its region's end: nothing that
 * follows mends that, however long the group is. */
static bool group_broken(const builder *b, const litryn_optimizer_group *g, size_t last)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const unsigned char cell = f ? litryn_paragraph_flow_cell(f, last) : 0;
    const size_t unit = cell ? b->row_first : last;
    if (cell && !(cell & LITRYN_FLOW_ROW_CLOSES))
    {
        return false;
    }
    if (cell && b->overflow_row != SIZE_MAX)
    {
        return true;
    }
    if (unit <= g->paragraph)
    {
        return false;
    }
    const litryn_paragraph_optimizer_paragraph *p =
        (const litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data + unit -
        b->result->held_paragraphs.held;
    return p->line_count && p[-1].line_count &&
           active_line(b, p->first_line)->flow.region !=
               active_line(b, p->first_line - 1)->flow.region;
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
 * without automatic hyphenation breaks, which selects where its best path is proved the full
 * pass's (litryn_optimizer_stands). A forced path and the line composer take one pass, every edge
 * admitted. */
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

/* Select one paragraph's breaks alone, then rewind every appended record. The flow search must
 * reproduce exactly these lines. The uniform search selects them from one mandatory break to the
 * next; the exact one, for a paragraph with lines of its own (litryn_optimizer_own_lines), whole,
 * since the lines before a break choose the measures after it: in the virtual suffix, where every
 * line stands below the one before it. */
static litryn_result free_breaks(builder *b, litryn_optimizer_segment_fn segment, size_t start,
                                 litryn_paragraph_optimizer_paragraph *p)
{
    const bool whole = litryn_optimizer_own_lines(b);
    const size_t lines = b->result->line_count;
    const size_t selected = litryn_optimizer_fast_selected(b);
    litryn_vector_clear(&b->forced);
    litryn_vector_clear(&b->forced_plan);
    b->forced_capture = true;
    state summary = {.cursor = {.region = whole ? b->request->flow->region_count : 0}};
    const candidate *c = b->candidates.data;
    size_t first = 0;
    litryn_result status = LITRYN_OK;
    for (size_t last = whole ? b->candidates.length - 1 : 0;
         status == LITRYN_OK && last < b->candidates.length; ++last)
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
        status = litryn_vector_reserve(&b->forced_plan, b->result->line_count - lines);
        for (size_t i = lines; status == LITRYN_OK && i < b->result->line_count; ++i)
        {
            status = litryn_vector_append(&b->forced_plan, &active_line(b, i)->selected, 1);
        }
    }
    litryn_optimizer_clear_states(b);
    litryn_optimizer_rewind_lines(b->result, lines);
    litryn_optimizer_fast_rewind(b, selected);
    return status;
}

/* `hyphenate-across` (LANGUAGE §6): the consumed boundary of the first of the paragraph's lines
 * from `first` that ends at an automatic hyphen whose next line stands past a column, frame or page
 * turn it may not end: any later region for `false`; for `spread`, past a region that starts a page
 * that is not a right page (a page turn). SIZE_MAX if none. A note's body, which stands past every
 * region until its areas take its lines, has none. */
static size_t across_violation(const builder *b, size_t first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    for (size_t i = first; i + 1 < b->result->line_count; ++i)
    {
        const size_t from = active_line(b, i)->flow.region;
        const size_t to = active_line(b, i + 1)->flow.region;
        if (active_line(b, i)->selected.source != LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ||
            to <= from || to >= f->region_count)
        {
            continue;
        }
        bool turn = b->request->scoring.across == 1;
        for (size_t r = from + 1; !turn && f->region_starts && r <= to; ++r)
        {
            turn = (litryn_paragraph_flow_region_start(f, r) & 2u) &&
                   !(litryn_paragraph_flow_region_start(f, r) & 8u);
        }
        if (turn)
        {
            return active_line(b, i)->selected.consumed_boundary;
        }
    }
    return SIZE_MAX;
}

/* Whether paragraph `pi`'s lines from `first` split leaving fewer lines on a side than its
 * `orphans` or `widows` asks (litryn_optimizer_keep_violation's rule, for one paragraph). */
static bool split_short(const builder *b, size_t pi, size_t first)
{
    const litryn_paragraph_flow *f = b->request->flow;
    const size_t end = b->result->line_count;
    if (!f->keep_count)
    {
        return false;
    }
    for (size_t at = first, next; at < end; at = next)
    {
        for (next = at + 1;
             next < end && active_line(b, next)->flow.region == active_line(b, at)->flow.region;
             ++next)
        {
        }
        if (active_line(b, at)->flow.region < f->region_count &&
            run_short(b, pi, at, next, first, end) != LITRYN_PARAGRAPH_KEEP_NONE)
        {
            return true;
        }
    }
    return false;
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

/* Paragraph pi's breaks, selected alone (PARAGRAPH_OPTIMIZATION "Free breaks kept"): where its
 * keep group is set again in this build, the search its first placement made, which
 * read none of what moved (the cursor, a floor, a widow's cut): its forced path, plan, kept lines,
 * kept record and pass, with the work it did counted in the paragraph's (*before, *safe_before
 * lowered by it) unless *counted: a search for the paragraph already counted there, which sets
 * it. A search barring `hyphenate-across` hyphens is made each time. Under
 * reuse_verify the search is made again and must find the same. */
static litryn_result group_free_breaks(builder *b, size_t pi, litryn_optimizer_segment_fn segment,
                                       size_t start, litryn_paragraph_optimizer_paragraph *p,
                                       litryn_paragraph_optimizer_work *before, size_t *safe_before,
                                       bool *counted)
{
    const bool was_counted = *counted;
    *counted = true;
    if (b->across_count)
    {
        return free_breaks(b, segment, start, p);
    }
    const litryn_optimizer_group_breaks *kept = b->group_breaks.data;
    for (size_t i = 0; i < b->group_breaks.length; ++i)
    {
        const litryn_optimizer_group_breaks *k = &kept[i];
        if (k->paragraph != pi || k->measure != b->free_measure)
        {
            continue;
        }
        if (b->request->reuse_verify)
        {
            const litryn_optimizer_group_breaks was = *k;
            TRY(free_breaks(b, segment, start, p));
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
        ++b->report.work.free_breaks_kept;
        return LITRYN_OK;
    }
    const litryn_paragraph_optimizer_work was = b->report.work;
    const size_t safe = b->report.interactive.safe_queries +
                        b->report.interactive.prepared_reuse_edges +
                        b->report.interactive.compact_prefix_safe_edges;
    TRY(free_breaks(b, segment, start, p));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    const litryn_optimizer_group_breaks k = {
        .paragraph = pi,
        .measure = b->free_measure,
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

/* The paragraph's measures, its first line's and its other lines' less their indents: free at
 * `measure` (builder.free_measure), or, zero, beside what its lines meet, where each line's own is
 * asked for as it is placed (region_measure). Its lane's, its span's and its turned cell's are its
 * own wherever it stands. */
static void set_measures(builder *b, size_t pi, litryn_layout_unit measure)
{
    b->free_measure = measure;
    const litryn_layout_unit full = b->split_lanes
                                        ? litryn_paragraph_flow_lane_measure(b->request->flow, pi)
                                    : b->span_measure ? b->span_measure
                                    : measure         ? measure
                                                      : b->request->max_inline_advance;
    b->body_measure = full > b->paragraph_indent ? full - b->paragraph_indent : 1;
    /* The paragraph's indent and first indent never sum below zero (line_indents). */
    b->first_measure = full > b->paragraph_indent + b->first_indent
                           ? full - b->paragraph_indent - b->first_indent
                           : 1;
    b->search_measure = b->following_measure = b->body_measure;
}

/* Moves the cursor to where paragraph pi's lines start: past its break, to its floor and below its
 * before-space. A break the position already satisfies does nothing (LANGUAGE §7): nothing is set
 * yet in a region that starts the column, frame or page it asks for. */
static litryn_result open_paragraph(builder *b, size_t pi)
{
    const litryn_paragraph_flow *flow = b->request->flow;
    const unsigned kind = flow ? litryn_paragraph_flow_break(flow, pi) : 0;
    if (kind && b->cursor.region < flow->region_count &&
        !(b->cursor.used == 0 &&
          (kind == 1 ||
           (flow->region_starts &&
            (litryn_paragraph_flow_region_start(flow, b->cursor.region) & (1u << (kind - 2)))))))
    {
        litryn_optimizer_next_region(b, &b->cursor);
        while (kind > 1 && b->cursor.region < flow->region_count &&
               (!flow->region_starts ||
                !(litryn_paragraph_flow_region_start(flow, b->cursor.region) & (1u << (kind - 2)))))
        {
            litryn_optimizer_next_region(b, &b->cursor);
        }
    }
    while (flow && b->cursor.region < litryn_paragraph_flow_start_region(flow, pi))
    {
        litryn_optimizer_next_region(b, &b->cursor);
    }
    return flow && flow->spacing_count ? litryn_optimizer_flow_before(b, pi) : LITRYN_OK;
}

/* The measure paragraph pi is first set free at (PARAGRAPH_OPTIMIZATION "Free and beside"): that
 * of the region its first line would start in, a note's body's the notes', one's across columns its
 * span's, whatever theirs are, a table's cell's the narrowest region's. Zero for one that is only
 * set beside what it meets: with no flow, or, where two regions' measures differ, a split paragraph
 * and a turned cell's. */
static litryn_result opening_measure(builder *b, size_t pi, litryn_layout_unit *out)
{
    const litryn_paragraph_flow *flow = b->request->flow;
    *out = 0;
    if (!flow || !flow->region_count)
    {
        return LITRYN_OK;
    }
    if (pi >= b->notes_from)
    {
        *out = litryn_optimizer_body_measure(b);
        return LITRYN_OK;
    }
    if (b->span_measure && !b->unbroken)
    {
        *out = b->span_measure;
        return LITRYN_OK;
    }
    *out = b->one_measure;
    if (*out || b->split_lanes || b->unbroken)
    {
        return LITRYN_OK;
    }
    if (b->in_cell)
    {
        *out = b->narrowest;
        return LITRYN_OK;
    }
    const litryn_optimizer_cursor from = b->cursor;
    const bool cut = b->limit_cut;
    TRY(open_paragraph(b, pi));
    litryn_optimizer_skip_full(b, &b->cursor);
    *out = litryn_optimizer_measure_at(b, b->cursor.region);
    b->cursor = from;
    b->limit_cut = cut;
    return LITRYN_OK;
}

/* A paragraph as place() sets it: what each setting of it starts from (set_paragraph). */
typedef struct paragraph_try
{
    size_t paragraph;
    litryn_optimizer_segment_fn segment, compose; /* The build's, and the paragraph's own. */
    litryn_paragraph_optimizer_paragraph p;       /* Its record before a line of it is set. */
    litryn_optimizer_cursor cursor;
    size_t selected;
    litryn_paragraph_optimizer_work before;
    size_t safe_before;
    bool reusing; /* It takes and gives plans (the bodies alone only through their store). */
    /* The report's, of plans found: a paragraph counts as it is set at last. */
    size_t hits, misses, partner_hits, kept, restacked;
} paragraph_try;

/* The settings of a paragraph at one measure, each without the hyphens the ones before it barred
 * (builder.across_barred). */
typedef struct measure_try
{
    litryn_layout_unit measure; /* Zero: beside what its lines meet. */
    /* Its search's work is its own, one kept from the group's first placement too, counted once
     * (group_free_breaks). */
    litryn_paragraph_optimizer_work before;
    size_t safe_before;
    bool counted;
    /* How the first came out, than which none that bars a hyphen may be worse: its pass, its lines
     * beyond tolerance, and whether it splits short. `settled`: one was, and the hyphen stays. */
    unsigned pass;
    size_t beyond;
    bool cut_short, settled;
} measure_try;

/* How setting a paragraph came out: it stands; it is to be set again at its measure, the hyphens
 * barred others now; or a line of it set free meets a wrap's block, a shaped region's edge or a
 * region of another measure. All but the first leave the build as it was. */
typedef enum set_outcome
{
    SET_STANDS,
    SET_AGAIN,
    SET_UNFREE
} set_outcome;

/* `hyphenate-across`: whether paragraph pi, its record `p` and its lines placed, is to be set again
 * (PARAGRAPH_OPTIMIZATION "Hyphens across regions"): without the hyphen a line of it may not end at
 * where it stands, which is barred, at most LITRYN_OPTIMIZER_ACROSS_BARS of them; or, where barring
 * the last one set a line further past its tolerance or split it short of its orphans or widows,
 * with it. */
static bool across_again(builder *b, size_t pi, const litryn_paragraph_optimizer_paragraph *p,
                         measure_try *m)
{
    if (m->settled || !litryn_optimizer_across_of(b, pi).bars)
    {
        return false;
    }
    const size_t bar = across_violation(b, p->first_line);
    if (bar == SIZE_MAX && !b->across_count)
    {
        return false;
    }
    size_t beyond = 0;
    for (size_t i = p->first_line; i < b->result->line_count; ++i)
    {
        beyond += active_line(b, i)->tolerance == LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
    }
    const bool cut_short = split_short(b, pi, p->first_line);
    if (!b->across_count)
    {
        m->pass = p->pass;
        m->beyond = beyond;
        m->cut_short = cut_short;
    }
    else if (p->pass > m->pass || beyond > m->beyond || (cut_short && !m->cut_short))
    {
        --b->across_count;
        m->settled = true;
        return true;
    }
    if (bar == SIZE_MAX || b->across_count == LITRYN_OPTIMIZER_ACROSS_BARS)
    {
        return false;
    }
    b->across_barred[b->across_count++] = bar;
    return true;
}

/* Undoes the setting of a paragraph: the build is as it was before it (`t`). */
static void set_undo(builder *b, const paragraph_try *t)
{
    litryn_optimizer_clear_states(b);
    litryn_optimizer_rewind_lines(b->result, t->p.first_line);
    litryn_optimizer_fast_rewind(b, t->selected);
    litryn_optimizer_reuse_rewind(b, t->paragraph);
    b->report.reuse_hits = t->hits;
    b->report.reuse_misses = t->misses;
    b->report.reuse_partner_hits = t->partner_hits;
    b->report.reuse_kept = t->kept;
    b->report.reuse_restacked = t->restacked;
    b->cursor = t->cursor;
}

static size_t safe_edges(const builder *b)
{
    return b->report.interactive.safe_queries + b->report.interactive.prepared_reuse_edges +
           b->report.interactive.compact_prefix_safe_edges;
}

/* Whether the lines from `first` on, set free, stand as set (litryn_optimizer_line_free). *other:
 * the measure of the first one's region where that is another than they were set at, else zero. */
static bool stands_free(const builder *b, size_t first, litryn_layout_unit *other)
{
    *other = 0;
    for (size_t i = first; !b->uniform_flow && i < b->result->line_count; ++i)
    {
        const litryn_paragraph_flow_line *l = &active_line(b, i)->flow;
        if (!litryn_optimizer_line_free(b, l->region, l->block_start, l->above + l->below))
        {
            const litryn_layout_unit measure =
                litryn_optimizer_measure_at(b, active_line(b, first)->flow.region);
            *other = measure != b->free_measure && !b->in_cell ? measure : 0;
            return false;
        }
    }
    return true;
}

/* Sets the paragraph from its cursor: free at the try's measure, or, zero, beside what its lines
 * meet, without the hyphens barred; its plan taken where the store has it. *other, where a line of
 * it set free did not stand so: the measure of its first line's region, if another. */
static litryn_result set_paragraph(builder *b, const paragraph_try *t, measure_try *m,
                                   litryn_layout_unit *other, set_outcome *set)
{
    const size_t pi = t->paragraph;
    const litryn_paragraph_flow *flow = b->request->flow;
    const litryn_layout_unit measure = m->measure;
    litryn_paragraph_optimizer_paragraph p = t->p;
    *set = SET_STANDS;
    *other = 0;
    set_measures(b, pi, measure);
    bool reused = false;
    const litryn_paragraph_optimizer_paragraph *replayed = NULL;
    litryn_vector_clear(&b->found);
    litryn_optimizer_resume_let_go(b->paragraph_resume);
    b->paragraph_resume = NULL;
    if (t->reusing)
    {
        TRY(litryn_optimizer_reuse_load(b, pi, &reused, &replayed));
    }
    if (reused)
    {
        const litryn_paragraph_optimizer_paragraph *ps = b->result->paragraphs.data;
        litryn_paragraph_optimizer_paragraph *loaded =
            (litryn_paragraph_optimizer_paragraph *)b->result->paragraphs.data +
            b->result->paragraphs.length - 1;
        loaded->floor_reason = p.floor_reason;
        loaded->floor_cause = p.floor_cause;
        return litryn_optimizer_reuse_save(b, pi, &ps[b->result->paragraphs.length - 1]);
    }
    p.pass = replayed ? replayed->pass : p.pass; /* The search's that found its breaks. */
    /* Set free without a measure of its own, its breaks are selected alone (free_breaks): by the
     * uniform search, or, where it has first lines of its own, by the exact one through the index.
     * A plan found elsewhere is its forced path, placed by the exact search, whose lines are
     * composed at their measure (flow_measure) and never read the index: its paragraph is not
     * indexed. Its candidates are collected only if that search runs, its lines not set without it
     * (litryn_optimizer_reuse_restack). */
    const bool own = litryn_optimizer_own_lines(b);
    const bool plain = measure && b->fast && !b->unbroken;
    const bool alone = plain && t->compose == t->segment && !b->split_lanes;
    const bool forced_exact = replayed && plain;
    if (!forced_exact)
    {
        TRY(replayed ? litryn_optimizer_reuse_forced(b, pi) : litryn_optimizer_candidates(b, pi));
        TRY(litryn_optimizer_fast_paragraph(b, pi, !alone || own));
    }
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    observe(b, 2, pi);
    size_t first = 0;
    size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
    TRY(open_paragraph(b, pi));
    state summary = {.cursor = b->cursor};
    const litryn_optimizer_cursor start_cursor = b->cursor;
    candidate *c = b->candidates.data;
    if (b->request->line_measure_count || flow)
    {
        /* With changing widths, a locally cheaper forced-line prefix can
         * leave a more expensive suffix. Select one complete paragraph path. */
        if (!forced_exact && (!b->candidates.length || !c[b->candidates.length - 1].mandatory))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_optimizer_segment_fn flow_compose = t->compose;
        /* A lane's measures are not the index's: placed by the exact search. A split paragraph's
         * plan found elsewhere (replayed) is its forced path there, at its lanes' measure. */
        if (forced_exact)
        {
            flow_compose = litryn_optimizer_exact_segment;
        }
        else if (alone)
        {
            TRY(group_free_breaks(b, pi, own ? litryn_optimizer_exact_segment : t->segment, start,
                                  &p, &m->before, &m->safe_before, &m->counted));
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
        const size_t paragraph_line = b->result->line_count;
        /* A plan found elsewhere is placed without its search where only placement decides
         * where its lines stand. */
        bool restacked = false;
        if (forced_exact && flow_compose == litryn_optimizer_exact_segment)
        {
            TRY(litryn_optimizer_reuse_restack(b, pi, &summary, &restacked));
        }
        if (forced_exact && !restacked)
        {
            TRY(litryn_optimizer_reuse_forced(b, pi));
            c = b->candidates.data;
            if (!b->candidates.length || !c[b->candidates.length - 1].mandatory)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_result composed =
            restacked ? LITRYN_OK
                      : passes(b, flow_compose, 0, b->candidates.length - 1, start, &summary, &p);
        litryn_vector_clear(&b->forced);
        TRY(composed);
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (flow_compose != t->compose)
        {
            const litryn_line_plan_line *expected = b->forced_plan.data;
            if (b->result->line_count - paragraph_line != b->forced_plan.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            for (size_t i = 0; i < b->forced_plan.length; ++i)
            {
                if (!same_plan_line(&expected[i], &active_line(b, paragraph_line + i)->selected))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        first = b->candidates.length;
    }
    for (size_t last = 0; last < b->candidates.length; ++last)
    {
        if (b->request->line_measure_count || flow)
        {
            break;
        }
        if (!c[last].mandatory)
        {
            continue;
        }
        TRY(passes(b, t->compose, first, last, start, &summary, &p));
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
        TRY(litryn_optimizer_place_lanes(b, b->split_lanes, p.first_line, b->result->line_count));
    }
    /* A note's body stands in its area, whatever the regions hold. */
    *set = across_again(b, pi, &p, m)                                              ? SET_AGAIN
           : measure && pi < b->notes_from && !stands_free(b, p.first_line, other) ? SET_UNFREE
                                                                                   : SET_STANDS;
    if (*set != SET_STANDS)
    {
        b->report.work.across_recompositions += *set == SET_AGAIN;
        b->report.work.unfree_paragraphs += *set == SET_UNFREE;
        set_undo(b, t);
        return LITRYN_OK;
    }
    if (flow && flow->spacing_count)
    {
        TRY(litryn_optimizer_flow_spacing(b, litryn_paragraph_flow_spacing(flow, pi).after));
    }
    p.line_count = b->result->line_count - p.first_line;
    const litryn_optimizer_cut cut = litryn_optimizer_cut_of(b, pi);
    const unsigned char cell = flow ? litryn_paragraph_flow_cell(flow, pi) : 0;
    /* A table's row past its region's end is every paragraph's in it. */
    bool roomless = cut.over != SIZE_MAX;
    for (size_t i = p.first_line; i < b->result->line_count; ++i)
    {
        const litryn_paragraph_flow_line *l = &active_line(b, i)->flow;
        p.beyond_tolerance += active_line(b, i)->tolerance == LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
        roomless |= flow && !cell && l->region < flow->region_count &&
                    (l->block_start + l->above + l->below >
                         litryn_paragraph_flow_region(flow, l->region).extent ||
                     (!measure && litryn_optimizer_line_over(b, l)));
    }
    p.gave = (unsigned char)((cut.parts || cut.split ? LITRYN_PARAGRAPH_GAVE_WAY : 0) |
                             (cut.bare ? LITRYN_PARAGRAPH_GAVE_ROWS : 0) |
                             (roomless ? LITRYN_PARAGRAPH_GAVE_ROOM : 0));
    p.demerits = summary.score;
    p.demerit_parts = summary.parts;
    p.overflow = summary.overflow;
    p.automatic_hyphens = summary.automatic;
    p.discretionaries = summary.discretionaries;
    p.authored_discretionaries = p.discretionaries - p.automatic_hyphens;
    p.states = b->report.work.states - m->before.states;
    p.edges = b->report.work.edges - m->before.edges;
    p.refusals = b->report.work.refused_edges - m->before.refused_edges;
    if (b->interactive)
    {
        if (safe_edges(b) == m->safe_before)
        {
            p.mode = LITRYN_PARAGRAPH_EXACT_FALLBACK;
            ++b->report.interactive.exact_fallbacks;
        }
        else if (b->report.work.materialized_edges == m->before.materialized_edges)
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
    TRY(litryn_optimizer_reuse_origins(b, pi, &p, replayed != NULL));
    p.identity = litryn_optimizer_reuse_identity(b, pi);
    TRY(litryn_optimizer_output_paragraph(b->result, &p));
    ++b->report.work.paragraphs;
    observe(b, 1, pi);
    if (t->reusing)
    {
        /* Its plan's body takes its kept search. */
        TRY(litryn_optimizer_reuse_save(b, pi, &p));
    }
    litryn_optimizer_resume_let_go(b->paragraph_resume);
    b->paragraph_resume = NULL;
    return LITRYN_OK;
}

/* Sets the paragraph free where it stands so, at the measure of the region its first line is in,
 * and beside what its lines meet where it does not (PARAGRAPH_OPTIMIZATION "Free and beside"); at
 * each, without the hyphens that may not end their lines there. */
static litryn_result set_paragraph_where(builder *b, const paragraph_try *t)
{
    litryn_layout_unit measure;
    /* What its own tries reach is its plan's; with the group's, the group's. */
    const size_t reached = b->reached;
    const size_t lines = b->result->line_count;
    b->reached = b->cursor.region;
    b->beside = false;
    TRY(opening_measure(b, t->paragraph, &measure));
    /* A first line that goes on to a region of another measure has the paragraph tried at that
     * one, once. */
    set_outcome set = SET_UNFREE;
    for (unsigned k = 0; set == SET_UNFREE; ++k)
    {
        measure_try m = {.measure = measure, .before = t->before, .safe_before = t->safe_before};
        litryn_layout_unit other = 0;
        b->beside |= !measure;
        b->across_count = 0;
        do
        {
            TRY(set_paragraph(b, t, &m, &other, &set));
            if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
            {
                return LITRYN_OK;
            }
        } while (set == SET_AGAIN);
        measure = k ? 0 : other;
    }
    const size_t end = b->result->line_count;
    b->asked = litryn_optimizer_deeper(
        b->asked, litryn_optimizer_paragraph_asked(
                      &t->cursor, end > lines ? &active_line(b, end - 1)->flow : NULL, b->reached,
                      b->beside));
    litryn_optimizer_reached(b, reached);
    return LITRYN_OK;
}

/* Where placing stands between paragraphs: the paragraph to place next, the keep group it is in,
 * the automatic hyphenation candidates taken so far, the phase (footnote bodies first), and whether
 * the group is known to be broken (group_broken) and placed on for what its notes ask. */
typedef struct place_state
{
    const litryn_paragraph_optimizer_request *base_request;
    size_t pi, automatic;
    litryn_optimizer_group group;
    bool note_phase, broken;
} place_state;

litryn_result litryn_optimizer_rewind(builder *b, const litryn_optimizer_group *from)
{
    if (from->paragraph <= b->tried.paragraph)
    {
        b->tried_table = from->paragraph < b->tried.paragraph ? SIZE_MAX : b->tried_table;
        b->tried = *from;
    }
    litryn_optimizer_clear_states(b);
    litryn_optimizer_tables_rewind(b, from->paragraph);
    litryn_optimizer_rewind_paragraphs(b->result, from->paragraph);
    litryn_optimizer_rewind_lines(b->result, from->line);
    litryn_optimizer_reuse_rewind(b, from->paragraph);
    litryn_optimizer_fast_rewind(b, from->selected);
    b->result->held_region = from->held_region;
    b->cursor = from->cursor;
    return litryn_optimizer_walk_back(b, from->paragraph);
}

/* The text is placed again from the keep group `from` on. */
static litryn_result place_again(builder *b, place_state *st, litryn_optimizer_group from)
{
    if (from.paragraph != st->group.paragraph)
    {
        group_breaks_clear(b);
    }
    b->over = SIZE_MAX;
    st->automatic = from.automatic;
    st->pi = from.paragraph;
    st->group = from;
    return litryn_optimizer_rewind(b, &from);
}

/* Places paragraphs from st->pi on: to the text's end (or, placing footnote bodies first, to
 * their end, ready to place the text from its start), or, given `stop`, until a keep group starts
 * at a paragraph at or past it, and a walk's until one starts that opens a run
 * (litryn_optimizer_run). */
static litryn_result place(builder *b, litryn_optimizer_segment_fn segment, place_state *st,
                           size_t stop)
{
    litryn_optimizer_group_opens(b, b->cursor.region);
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
            st->note_phase = false;
            TRY(place_again(b, st, (litryn_optimizer_group){0}));
            break; /* The text is placed next (build). */
        }
        if (st->pi == b->notes_from && !st->note_phase)
        {
            /* The bodies compose again as they did alone; their lines are placed after the loop
             * (litryn_optimizer_notes_finish), those still owed below a span that ends the text in
             * columns opened there. */
            b->text_end = b->cursor;
            TRY(litryn_optimizer_run_takes(b, st->pi) ? LITRYN_OK
                                                      : litryn_optimizer_run_next(b, st->pi));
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
        if (!litryn_optimizer_run_takes(b, st->pi))
        {
            if (st->group.paragraph != st->pi)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT; /* Groups end at a class change. */
            }
            TRY(litryn_optimizer_run_next(b, st->pi));
        }
        if (b->entries.element_size)
        {
            b->entries.length = b->result->paragraphs.length; /* Placed again, a later one's go. */
            TRY(litryn_vector_append(&b->entries, &b->cursor, 1));
        }
        if (st->pi == st->group.paragraph)
        {
            st->group.line = b->result->line_count;
            st->group.automatic = st->automatic;
            st->group.selected = litryn_optimizer_fast_selected(b);
            st->group.cursor = b->cursor;
            st->group.held_region = b->result->held_region;
            st->broken = false;
        }
        const litryn_paragraph_flow *flow = b->request->flow;
        const litryn_paragraph_optimizer_paragraph p = {
            .input_paragraph = st->pi,
            .first_line = b->result->line_count,
            .start_region_floor = flow ? litryn_paragraph_flow_start_region(flow, st->pi) : 0,
            .floor_reason =
                b->floor_reasons ? b->floor_reasons[st->pi] : LITRYN_PARAGRAPH_KEEP_NONE,
            .floor_cause = b->floor_causes ? b->floor_causes[st->pi] : 0};
        b->paragraph_first_line = p.first_line;
        b->notes_give = litryn_optimizer_cut_of(b, st->pi).notes;
        b->over = litryn_optimizer_cut_of(b, st->pi).over;
        b->paragraph_indent = flow ? litryn_paragraph_flow_indent(flow, st->pi) : 0;
        const litryn_paragraph_flow_cap cap =
            flow ? litryn_paragraph_flow_cap_at(flow, st->pi) : (litryn_paragraph_flow_cap){0};
        b->cap_lines = cap.lines;
        b->cap_width = cap.width;
        /* The cap's end and the first line's are bytes from the paragraph's start. */
        const size_t origin = litryn_typesetting_paragraph_at(&b->text, st->pi).logical_start;
        b->cap_end = cap.lines ? origin + cap.end : 0;
        b->cap_bar = SIZE_MAX;
        const size_t first_end =
            flow ? litryn_paragraph_flow_first_line_end(flow, st->pi) : SIZE_MAX;
        b->first_end = first_end == SIZE_MAX ? SIZE_MAX : origin + first_end;
        b->in_cell = flow && litryn_paragraph_flow_cell(flow, st->pi);
        b->unbroken = flow && litryn_paragraph_flow_cell_measure(flow, st->pi) != 0;
        b->first_indent = flow ? litryn_paragraph_flow_line_indent(flow, st->pi, 0) : 0;
        /* A split paragraph's lines are measured in its lane as in a column of the lane's width
         * (litryn_paragraph_flow.split_measures): its first line in the first lane. */
        b->split_lanes = flow ? litryn_paragraph_flow_lanes(flow, st->pi) : 0;
        /* A spanning paragraph's are measured likewise in a region of its span's width. */
        b->span_measure = flow && litryn_paragraph_flow_span(flow, st->pi) > 1 && b->band_flow
                              ? litryn_paragraph_flow_span_measure(flow, st->pi)
                              : 0;
        b->span_measure = turned_measure(b, flow, st->pi, b->span_measure);
        paragraph_try t = {.paragraph = st->pi,
                           .segment = segment,
                           .compose = litryn_optimizer_line_oriented(b, st->pi)
                                          ? litryn_optimizer_line_segment
                                          : segment,
                           .p = p,
                           .selected = litryn_optimizer_fast_selected(b),
                           .before = b->report.work,
                           .safe_before = safe_edges(b),
                           .reusing = !st->note_phase || b->reuse_bodies,
                           .hits = b->report.reuse_hits,
                           .misses = b->report.reuse_misses,
                           .partner_hits = b->report.reuse_partner_hits,
                           .kept = b->report.reuse_kept,
                           .restacked = b->report.reuse_restacked};
        observe(b, 0, st->pi);
        b->break_range = litryn_linebreak_read(&b->breaks, &b->break_reader, st->pi);
        b->hyphen_base = st->automatic;
        b->hyphen_count = litryn_hyphenation_candidates_from(&b->hyphens, st->pi, st->automatic);
        const bool kept_paragraph = litryn_optimizer_reuse_kept(b, st->pi);
        b->candidates_kept =
            kept_paragraph ? b->break_range.opportunity_count + b->hyphen_count : 0;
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
        observe(b, 1, st->pi);
        TRY(litryn_optimizer_table_open(b, st->pi, &st->group));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (b->table_redo)
        {
            b->table_redo = false;
            TRY(place_again(b, st, b->table_again));
            continue;
        }
        t.cursor = b->cursor;
        TRY(set_paragraph_where(b, &t));
        b->free_measure = 0;
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        TRY(litryn_optimizer_table_close(b, st->pi, &st->group));
        b->over = SIZE_MAX;
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        if (b->table_redo)
        {
            b->table_redo = false;
            TRY(place_again(b, st, b->table_again));
            continue;
        }
        const bool ends = !litryn_optimizer_kept_on(b, st->pi);
        st->broken = st->broken || (!ends && group_broken(b, &st->group, st->pi));
        if (ends || (st->broken && !litryn_optimizer_notes_wait(b, &st->group, st->pi)))
        {
            size_t cause = st->pi;
            litryn_optimizer_cut cut = LITRYN_OPTIMIZER_UNCUT;
            const litryn_paragraph_keep_reason broken =
                flow && flow->keep_count && !st->note_phase
                    ? litryn_optimizer_keep_violation(b, st->group.paragraph, st->pi, &cause, &cut)
                    : LITRYN_PARAGRAPH_KEEP_NONE;
            if (broken != LITRYN_PARAGRAPH_KEEP_NONE && cut.line != SIZE_MAX)
            {
                /* A widow: the run before it ends early, and the group is set again with it. */
                *litryn_optimizer_cut_made(b, cause) = cut;
                ++b->report.work.widow_cuts;
                TRY(place_again(b, st, st->group));
                continue;
            }
            if (broken != LITRYN_PARAGRAPH_KEEP_NONE)
            {
                const bool stays =
                    litryn_optimizer_notes_yield(b, &st->group, st->pi) ||
                    litryn_optimizer_group_gives(
                        b, &st->group, active_line(b, st->group.line)->flow.region, st->pi, cause);
                TRY(stays ? LITRYN_OK
                          : litryn_optimizer_group_on(b, st->group.paragraph, st->group.line,
                                                      st->pi, broken, cause));
                TRY(place_again(b, st, st->group));
                continue;
            }
        }
        if (ends)
        {
            if (b->objects.flow && !st->note_phase && st->pi < b->notes_from)
            {
                /* The text again around an object it now holds, or its group further on. */
                litryn_optimizer_group again;
                bool redo = false;
                TRY(litryn_optimizer_objects_place(b, &st->group, st->pi, &again, &redo));
                if (redo)
                {
                    TRY(place_again(b, st, again));
                    continue;
                }
            }
            litryn_optimizer_reuse_read(b);
            litryn_optimizer_group_opens(b, b->cursor.region);
            st->group.paragraph = st->pi + 1;
            group_breaks_clear(b);
        }
        ++st->pi;
        if (st->pi == st->group.paragraph &&
            (st->pi >= stop || (b->walker && !litryn_optimizer_run_takes(b, st->pi))))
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
    place_state st = {.base_request = p->base_request,
                      .pi = from,
                      .group = {.paragraph = from},
                      .automatic = automatic};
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
    q.flow = b->given; /* Without the blocks, floors and bands of what this build has placed. */
    q.reuse = store;
    q.local_edit = false;
    q.reuse_verify = false;
    litryn_paragraph_optimizer_report report;
    memset(&report, 0, sizeof(report));
    TRY(litryn_optimizer_build_common(b->result->allocator, &q, b->interactive ? &b->options : NULL,
                                      b->interactive, p->segment, &report, NULL, 0, NULL));
    litryn_paragraph_optimizer_destroy(report.result);
    return report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY ? LITRYN_OK
                                                              : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* With footnotes (litryn_paragraph_flow.note_bodies) their bodies, the last paragraphs, are
 * composed first, alone, in the virtual suffix, which gives their lines' heights; the records are
 * dropped, and every paragraph is composed in order, the bodies again where they were. The last
 * generation may lend them (*lent) unless `fresh`. */
static litryn_result bodies(const placer *p, bool fresh, bool *lent)
{
    builder *b = p->b;
    *lent = false;
    if (b->notes_from >= b->breaks.paragraph_count)
    {
        return LITRYN_OK;
    }
    TRY(litryn_optimizer_measure_bodies(b, fresh, lent));
    if (*lent)
    {
        return LITRYN_OK;
    }
    place_state st = {.base_request = p->base_request,
                      .pi = b->notes_from,
                      .group = {.paragraph = b->notes_from},
                      .automatic = litryn_hyphenation_first_candidate(&b->hyphens, b->notes_from),
                      .note_phase = true};
    b->cursor = (litryn_optimizer_cursor){.region = b->request->flow->region_count};
    TRY(litryn_optimizer_reuse_bodies(b, true));
    return place(b, p->segment, &st, SIZE_MAX);
}

static litryn_result build(builder *b, litryn_optimizer_segment_fn segment)
{
    placer p = {.b = b, .segment = segment, .base_request = b->request};
    bool lent;
    TRY(bodies(&p, false, &lent));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    /* A local edit: a walk over the last generation, which takes every paragraph it does not place;
     * else every paragraph is placed. */
    size_t automatic = 0;
    bool walked = false;
    TRY(litryn_optimizer_walk(b, place_from, build_cold, &p, &automatic, &walked));
    if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
    {
        return LITRYN_OK;
    }
    b->request = p.base_request;
    if (!walked && lent)
    {
        TRY(bodies(&p, true, &lent));
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
    }
    if (!walked)
    {
        /* The text, whose last frame is balanced, then the bodies of its notes. */
        place_state st = {.base_request = p.base_request};
        TRY(place(b, segment, &st, b->notes_from));
        if (b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            size_t first;
            size_t end;
            litryn_layout_unit extent;
            TRY(litryn_optimizer_balances(b, &first, &end)
                    ? litryn_optimizer_balance(b, first, end, &extent)
                    : LITRYN_OK);
            TRY(place(b, segment, &st, SIZE_MAX));
        }
        if (b->report.outcome != LITRYN_PARAGRAPH_OPTIMIZER_READY)
        {
            return LITRYN_OK;
        }
        automatic = st.automatic;
    }
    b->request = p.base_request;
    if (automatic != b->hyphens.candidate_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_optimizer_notes_finish(b));
    observe(b, 3, SIZE_MAX);
    litryn_optimizer_clear_states(b);
    return litryn_optimizer_replay(b);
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

/* A paragraph's first line as the probe for its end measures it (litryn_optimizer_line_fn). */
static litryn_result first_line(builder *b, candidate *c, size_t from, size_t start,
                                const state *previous, evaluated *e)
{
    (void)start;
    return litryn_optimizer_evaluate_measure(b, c, from, previous->prefix, b->first_measure,
                                             b->body_measure, previous->lines, e);
}

/* Whether the edge from the paragraph's start to candidate `c` fits its first measure: the
 * search's own evaluation of that line, scored fit-first, leaves no overflow (LANGUAGE §4). */
static litryn_result first_fits(builder *b, candidate *c, size_t start, bool *fits)
{
    evaluated e;
    TRY(first_line(b, c, start, start, &(state){0}, &e));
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
static litryn_result first_fit_all(builder *b, litryn_paragraph_first_line *asked, size_t asks)
{
    const litryn_paragraph_optimizer_request *base = b->request;
    const litryn_paragraph_flow *flow = base->flow;
    for (size_t k = 0; k < asks; ++k)
    {
        const size_t pi = asked[k].paragraph;
        if (pi >= b->breaks.paragraph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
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
        const litryn_paragraph_flow_cap cap =
            flow ? litryn_paragraph_flow_cap_at(flow, pi) : (litryn_paragraph_flow_cap){0};
        b->cap_lines = cap.lines;
        b->cap_width = cap.width;
        b->cap_end =
            cap.lines ? litryn_typesetting_paragraph_at(&b->text, pi).logical_start + cap.end : 0;
        b->cap_bar = SIZE_MAX;
        b->first_end = SIZE_MAX;
        b->unbroken = flow && litryn_paragraph_flow_cell_measure(flow, pi) != 0;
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
        size_t at = litryn_hyphenation_first_candidate(&b->hyphens, pi);
        TRY(collect(b, pi, &at));
        candidate *cs = b->candidates.data;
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
        const size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
        size_t chosen = SIZE_MAX; /* Of the candidates. */
        bool fitted = false;
        unsigned misses = 0;
        for (size_t ci = 0; ci <= last; ++ci)
        {
            candidate *c = &cs[ci];
            /* An automatic hyphen only where the style keeps the face: the prose policy
             * hyphenates within one face, and the word's rest, after the first line, takes the
             * face of the paragraph's own text, which this probe does not shape. An authored
             * discretionary break (`\\-`) is one wherever written. */
            const bool hyphen = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
            litryn_optimizer_bar bar = {.barred = hyphen && !asked[k].hyphenated};
            if (!bar.barred)
            {
                TRY(litryn_optimizer_break(b, ci, start, start, cs[last].line.visible_end,
                                           &(state){0}, first_line, &bar));
            }
            if (bar.barred)
            {
                continue;
            }
            bool fits;
            TRY(first_fits(b, c, start, &fits));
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
        asked[k].end = cs[chosen].line.consumed_boundary;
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
        size_t start = litryn_typesetting_paragraph_at(&b->text, pi).logical_start;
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
                                            litryn_paragraph_first_line *first_lines,
                                            size_t first_line_count, litryn_layout_unit *unbroken)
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
        const litryn_paragraph_region_map map = flow->region_map;
        if (map.count > flow->region_count || (map.count && !map.ranges))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t stored = 0;
        for (size_t i = 0; i < map.count; ++i)
        {
            const litryn_paragraph_region_range *range = map.ranges + i;
            const size_t end = i + 1 < map.count ? range[1].start : flow->region_count;
            if ((!i && range->start) || range->first != stored || end > flow->region_count ||
                range->start >= end || !range->period || range->period > end - range->start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            stored += range->period;
        }
        const size_t samples = litryn_paragraph_region_samples(flow);
        for (size_t i = 0; i < samples; ++i)
        {
            if (flow->regions[i].measure <= 0 || flow->regions[i].extent <= 0 ||
                (flow->region_starts && (flow->region_starts[i] & ~15u)) ||
                (flow->balance && (flow->balance[i] & ~3u || flow->balance[i] == 2)))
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
            (flow->objects &&
             (!flow->objects->next || !flow->objects->read || !flow->objects->place)) ||
            ((flow->wrap_count || shaped || flow->objects) &&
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
                w->right > litryn_paragraph_flow_region(flow, w->region).measure)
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
        for (size_t i = 0; flow->first_kinds && i < samples; ++i)
        {
            if (flow->first_kinds[i] > LITRYN_FLOW_FIRST_LENGTH || flow->first_lengths[i] < 0 ||
                flow->first_lengths[i] > (INT64_C(1) << 52))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t i = 0; arrays && flow->first_kinds && i < 2 * flow->first_count; ++i)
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
                 .seen = SIZE_MAX,
                 .over = SIZE_MAX,
                 .overflow_row = SIZE_MAX,
                 .tried_table = SIZE_MAX,
                 .pass = LITRYN_OPTIMIZER_PASS_ANY,
                 .interactive = interactive,
                 .options = options ? *options : (litryn_paragraph_interactive_options){0},
                 .intrinsic = options ? options->spacing_intrinsic : NULL,
                 .intrinsic_user = options ? options->spacing_intrinsic_user : NULL,
                 .report = {.paragraph = SIZE_MAX, .line_start = SIZE_MAX, .boundary = SIZE_MAX}};
    TRY(litryn_linebreak_get(request->linebreak, &b.breaks));
    b.given = request->flow;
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
    if (request->flow && request->flow->objects)
    {
        /* Their blocks join the builder's own flow (litryn_optimizer_objects_begin). */
        resolved_flow = *request->flow;
        effective = *request;
        effective.flow = &resolved_flow;
        request = &effective;
        b.request = request;
    }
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
        if (request->flow != &resolved_flow)
        {
            resolved_flow = *request->flow;
            effective = *request;
            effective.flow = &resolved_flow;
            request = &effective;
            b.request = request;
        }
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
    for (size_t i = 0; request->flow && i < litryn_paragraph_region_samples(request->flow); ++i)
    {
        const litryn_layout_unit measure = request->flow->regions[i].measure;
        const litryn_layout_unit extent = request->flow->regions[i].extent;
        b.narrowest = !b.narrowest || measure < b.narrowest ? measure : b.narrowest;
        b.widest = measure > b.widest ? measure : b.widest;
        b.tallest = extent > b.tallest ? extent : b.tallest;
    }
    if (request->flow && request->flow->region_count)
    {
        const litryn_paragraph_flow *flow = request->flow;
        b.one_measure = b.narrowest == b.widest ? b.widest : 0;
        b.past_measure = litryn_paragraph_flow_region(flow, flow->region_count - 1).measure;
        for (size_t i = 0; flow->shaped && !b.shaped_flow && i < flow->region_count; ++i)
        {
            b.shaped_flow = flow->shaped[i] != 0;
        }
        b.uniform_flow = b.one_measure && !b.shaped_flow && !flow->wrap_count && !flow->objects;
        if (interactive && b.one_measure && request->max_inline_advance != b.one_measure)
        {
            if (request != &effective)
            {
                effective = *request;
                request = &effective;
                b.request = request;
            }
            effective.max_inline_advance = b.one_measure;
        }
    }
    b.unequal_lines = request->flow && request->flow->region_count && !b.uniform_flow;
    for (size_t i = 1; !b.unequal_lines && i < request->line_measure_count; ++i)
    {
        b.unequal_lines = request->line_measures[i] != request->line_measures[0];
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
                                &b.cells,
                                &b.tables,
                                &b.learnt,
                                &b.again,
                                &b.result->feet};
    const size_t sizes[] = {sizeof(litryn_paragraph_optimizer_paragraph),
                            sizeof(litryn_paragraph_optimizer_line),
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
                            sizeof(litryn_optimizer_cell),
                            sizeof(litryn_optimizer_table),
                            sizeof(litryn_optimizer_table_learnt),
                            sizeof(litryn_optimizer_again),
                            sizeof(litryn_optimizer_foot)};
    const size_t aligns[] = {_Alignof(litryn_paragraph_optimizer_paragraph),
                             _Alignof(litryn_paragraph_optimizer_line),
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
                             _Alignof(litryn_optimizer_cell),
                             _Alignof(litryn_optimizer_table),
                             _Alignof(litryn_optimizer_table_learnt),
                             _Alignof(litryn_optimizer_again),
                             _Alignof(litryn_optimizer_foot)};
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors) && status == LITRYN_OK; ++i)
    {
        status = litryn_vector_init(vectors[i], allocator, sizes[i], aligns[i]);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_plan_ranges_init(&b.result->held_paragraphs, allocator);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_plan_ranges_init(&b.result->held_lines, allocator);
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
    if (status == LITRYN_OK && (resolved_flow.keep_count || resolved_flow.objects))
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
            const size_t cause = 0;
            status = litryn_vector_append(&b.floor_reason_store, &none, 1);
            if (status == LITRYN_OK)
            {
                status = litryn_vector_append(&b.floor_cause_store, &cause, 1);
            }
        }
        b.floor_reasons = b.floor_reason_store.data;
        b.floor_causes = b.floor_cause_store.data;
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&b.cuts, allocator, sizeof(litryn_optimizer_cut),
                                        _Alignof(litryn_optimizer_cut));
        }
        const litryn_optimizer_cut none = LITRYN_OPTIMIZER_UNCUT;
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
    }
    if (status == LITRYN_OK && resolved_flow.objects && !probe)
    {
        status = litryn_optimizer_objects_begin(&b, &resolved_flow);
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
        status = first_fit_all(&b, first_lines, first_line_count);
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
    if (status == LITRYN_OK && b.report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY && !probe)
    {
        status = litryn_optimizer_reuse_begin(&b);
        status = status == LITRYN_OK ? litryn_optimizer_edits_begin(&b) : status;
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
    }
    if (!probe)
    {
        litryn_optimizer_reuse_finish(&b, status == LITRYN_OK &&
                                              b.report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY);
    }
    litryn_vector_destroy(&b.edit_runs);
    litryn_vector_destroy(&b.edit_offsets);
    litryn_vector_destroy(&b.kept_takes);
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
    litryn_vector_destroy(&b.cells);
    litryn_vector_destroy(&b.tables);
    litryn_vector_destroy(&b.learnt);
    litryn_vector_destroy(&b.again);
    litryn_optimizer_objects_end(&b);
    litryn_vector_destroy(&b.floors);
    litryn_vector_destroy(&b.cuts);
    litryn_vector_destroy(&b.entries);
    litryn_vector_destroy(&b.band_starts);
    litryn_vector_destroy(&b.band_lengths);
    litryn_vector_destroy(&b.band_kinds);
    litryn_vector_destroy(&b.band_balance);
    litryn_note_measurements_drop(b.notes);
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
        b.report.held_selection_lines = b.result->held_lines.held;
        b.report.result = b.result;
    }
    if (status == LITRYN_OK)
    {
        b.report.splice = b.splice;
        if (b.splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && b.report.result)
        {
            b.report.stretches = b.result->stretches;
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
    litryn_driver_sequence_drop(r->plans);
    litryn_driver_sequence_drop(r->starts);
    litryn_plan_ranges_destroy(&r->held_paragraphs);
    litryn_plan_ranges_destroy(&r->held_lines);
    litryn_stretch_list_destroy(&r->stretch_list);
    litryn_vector_destroy(&r->tracking_lines);
    litryn_font_expansion_destroy(r->expansion);
    litryn_vector_destroy(&r->expansion_lines);
    litryn_justification_destroy(r->justification);
    litryn_line_compose_destroy(r->composition);
    litryn_vector_destroy(&r->paragraphs);
    litryn_vector_destroy(&r->lines);
    litryn_optimizer_bands_drop(r->bands);
    litryn_vector_destroy(&r->feet);
    litryn_vector_destroy(&r->objects);
    litryn_vector_destroy(&r->wraps);
    litryn_driver_sequence_drop(r->areas);
    litryn_note_measurements_drop(r->notes);
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_paragraph_optimizer_result));
}

litryn_result litryn_paragraph_optimizer_get(const litryn_paragraph_optimizer_result *r,
                                             litryn_paragraph_optimizer_view *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The text's last run, which ends with it, and the bands its paragraphs are set in. */
    const litryn_optimizer_bands *s = r->bands;
    const litryn_balanced_frame *last = litryn_optimizer_last_run(s)->balanced;
    *out = (litryn_paragraph_optimizer_view){
        .linebreak = r->linebreak,
        .hyphenation = r->hyphenation,
        .paragraph_count = litryn_optimizer_paragraph_count(r),
        .totals = &r->totals,
        .line_count = r->line_count,
        .composition = r->composition,
        .justification = r->justification,
        .expansion = r->expansion,
        .result = r,
        .expansion_line_count = r->expansion_lines.element_size ? r->line_count : 0,
        .tracking = r->tracking,

        .tracking_line_count = r->tracking_lines.element_size ? r->line_count : 0,
        .balance = last && last->balance.extent ? last->balance : (litryn_paragraph_balance){0},
        .regions = s->regions.data,
        .bands = s->bands.data,
        .region_count = s->bands.length,
        .areas = r->areas,
        .objects = r->objects.data,
        .object_count = r->objects.length,
        .wraps = r->wraps.data,
        .wrap_count = r->wraps.length};
    size_t lines;
    litryn_note_areas_totals(r->areas, &out->area_count, &lines);
    return LITRYN_OK;
}

litryn_justification_request litryn_optimizer_spacing_request(const litryn_optimizer_builder *b,
                                                              const litryn_line_compose_result *c)
{
    litryn_justification_request q = {.composition = c,
                                      .policy = b->request->spacing_policy,
                                      .policy_user = b->request->spacing_user,
                                      .fitting = b->request->fitting,
                                      .fitting_user = b->request->fitting_user,
                                      .start_aligned = b->request->start_aligned,
                                      .justify_last = b->request->justify_last,
                                      .paragraph_justify_last = b->request->paragraph_justify_last,
                                      .paragraph_start_aligned =
                                          b->request->paragraph_start_aligned,
                                      .paragraph_fitting = b->request->paragraph_fitting,
                                      .paragraph_count = b->request->settings_count};
    if (q.paragraph_count && b->request->uniform_spacing)
    {
        q.start_aligned = q.paragraph_start_aligned[0];
        q.justify_last = q.paragraph_justify_last && q.paragraph_justify_last[0];
        if (q.start_aligned)
        {
            q.policy = NULL;
        }
        if (!q.paragraph_fitting[0])
        {
            q.fitting = NULL;
        }
        q.paragraph_count = 0;
        q.paragraph_start_aligned = q.paragraph_justify_last = q.paragraph_fitting = NULL;
    }
    return q;
}

litryn_result
litryn_paragraph_optimizer_first_lines(litryn_allocator allocator,
                                       const litryn_paragraph_optimizer_request *request,
                                       const litryn_paragraph_interactive_options *options,
                                       litryn_paragraph_first_line *asked, size_t count)
{
    if (!asked)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_optimizer_report report;
    return litryn_optimizer_build_common(allocator, request, options, true, NULL, &report, asked,
                                         count, NULL);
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
    return litryn_optimizer_build_common(allocator, request, options, true, NULL, &report, NULL, 0,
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
        p->break_before > 5)
    {
        return false;
    }
    for (size_t k = 0; k < 2; ++k)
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
