#include "paragraph_search_oracle.h"

#include "paragraph_score.h"

typedef litryn_optimizer_builder builder;
typedef litryn_optimizer_candidate candidate;
typedef litryn_optimizer_state state;
typedef litryn_optimizer_evaluated evaluated;
#define TRY(call) \
    do \
    { \
        litryn_result status_ = (call); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

/* A line's compressed width as fit-first overflow sees it: less every capacity on a nonempty
 * justified soft line (and last line, under `full-justify`), its width alone on any other
 * (paragraph_score.c). */
static litryn_layout_unit compressed(const builder *b, const evaluated *e)
{
    const litryn_justification_line *f = &e->facts[0];
    if (!litryn_optimizer_adjusted(b, &e->lines[0]) || b->request->start_aligned ||
        !e->lines[0].display_length)
    {
        return f->effective_natural_advance;
    }
    litryn_layout_unit c = f->effective_natural_advance - f->total_shrink;
    c -= b->request->expansion_policy ? e->expansion[0].shrink : 0;
    return c - (b->request->tracking_policy ? e->tracking[0].shrink : 0);
}

/* One line composed exactly, from start to candidate ci after prefix; *ok false where the search
 * would not compose it or it is refused, two records or anything but OK. */
static litryn_result exact_line(builder *b, size_t ci, size_t start,
                                const litryn_compose_prefix *prefix, size_t lines, evaluated *e,
                                bool *ok)
{
    const candidate *c = litryn_optimizer_candidate_at(b, ci);
    *e = (evaluated){0};
    *ok = false;
    if ((prefix && litryn_compose_prefix_end(prefix) > c->line.visible_end) ||
        (c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION && c->word_start < start))
    {
        return LITRYN_OK;
    }
    b->search_measure = litryn_optimizer_line_measure(b, lines);
    b->following_measure = litryn_optimizer_line_measure(b, lines + 1);
    const litryn_result status = litryn_optimizer_evaluate(b, c, start, prefix, lines, e);
    if (status == LITRYN_ERROR_OUT_OF_MEMORY)
    {
        return status;
    }
    *ok = status == LITRYN_OK && b->report.outcome == LITRYN_PARAGRAPH_OPTIMIZER_READY &&
          e->usable && e->count == 1;
    b->report.outcome = LITRYN_PARAGRAPH_OPTIMIZER_READY;
    if (!*ok)
    {
        litryn_compose_prefix_destroy(status == LITRYN_OK ? e->composed.prefix : NULL);
        e->composed.prefix = NULL;
    }
    return LITRYN_OK;
}

/* A line's fit-first overflow: its compressed width past its target (with what protrusion adds). */
static litryn_layout_unit overflow(const builder *b, const evaluated *e)
{
    const litryn_layout_unit over = compressed(b, e) - e->facts[0].target_advance;
    return over > 0 ? over : 0;
}

/* Runs the oracle with the search's report and measures untouched but its counters. */
typedef struct saved_report
{
    litryn_paragraph_optimizer_report report;
    litryn_layout_unit search_measure, following_measure;
} saved_report;

static void enter(const builder *b, saved_report *saved)
{
    saved->report = b->report;
    saved->search_measure = b->search_measure;
    saved->following_measure = b->following_measure;
}

static void leave(builder *b, const saved_report *saved, size_t checks, size_t failures,
                  size_t overstated, size_t patches)
{
    b->report = saved->report;
    b->report.interactive.retirement_oracle_patches += patches;
    b->report.interactive.retirement_oracle_checks += checks;
    b->report.interactive.retirement_oracle_failures += failures;
    b->report.interactive.retirement_oracle_overstated += overstated;
    b->search_measure = saved->search_measure;
    b->following_measure = saved->following_measure;
}

/* The lines of `count` states from `first` to candidate ci, all refused unseen, composed exactly:
 * *failures counts one the pass admits, or that overflows by less than `bound`. */
static litryn_result refused_lines(builder *b, size_t ci, size_t start, size_t first, size_t count,
                                   litryn_layout_unit bound, size_t *checks, size_t *failures)
{
    const candidate *c = litryn_optimizer_candidate_at(b, ci);
    for (size_t j = first; j < first + count; ++j)
    {
        const state *s = &((const state *)b->states.data)[j];
        evaluated e;
        bool ok = false;
        TRY(exact_line(b, ci, start, s->prefix, s->lines, &e, &ok));
        if (ok)
        {
            state next = {0};
            const litryn_result status = litryn_optimizer_score_line(
                b, c, &e.facts[0], &e.lines[0], &e.expansion[0], &e.tracking[0], &next, 0);
            litryn_compose_prefix_destroy(e.composed.prefix);
            TRY(status);
            ++*checks;
            *failures += litryn_optimizer_tolerated(b, &next) || overflow(b, &e) < bound;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_optimizer_oracle_dead(builder *b, size_t ci, size_t start, size_t first,
                                           size_t count, litryn_layout_unit bound)
{
    if (!b->options.retirement_oracle)
    {
        return LITRYN_OK;
    }
    saved_report saved;
    size_t checks = 0;
    size_t failures = 0;
    enter(b, &saved);
    const litryn_result status =
        refused_lines(b, ci, start, first, count, bound, &checks, &failures);
    leave(b, &saved, checks, failures, 0, 0);
    return status;
}

litryn_result litryn_optimizer_oracle_short(builder *b, size_t ci, size_t start, size_t first,
                                            size_t count)
{
    if (!b->options.retirement_oracle)
    {
        return LITRYN_OK;
    }
    saved_report saved;
    size_t checks = 0;
    size_t failures = 0;
    enter(b, &saved);
    const litryn_result status = refused_lines(b, ci, start, first, count, 0, &checks, &failures);
    leave(b, &saved, 0, failures, 0, 0);
    b->report.interactive.retirement_oracle_short_lines += checks;
    return status;
}

/* The exchange through midpoint candidate mi from a state at start (its prefix and lines) to
 * destination di: the joined line's compressed width less its parts', exactly; what protrusion
 * adds to the joined line's target beyond the head's (*hang); and whether the parts' overflows
 * exceed the joined line's by more than rounding (*split). */
static litryn_result exchange(builder *b, size_t start, const litryn_compose_prefix *prefix,
                              size_t lines, size_t mi, size_t di, bool *ok,
                              litryn_layout_unit *gain, litryn_layout_unit *tail,
                              litryn_layout_unit *hang, bool *split)
{
    const size_t middle = litryn_optimizer_candidate_at(b, mi)->line.consumed_boundary;
    evaluated head;
    evaluated rest;
    evaluated joined = {0};
    bool a = false;
    bool r = false;
    bool j = false;
    TRY(exact_line(b, mi, start, prefix, lines, &head, &a));
    litryn_result status = LITRYN_OK;
    if (a)
    {
        status = exact_line(b, di, middle, head.composed.prefix, lines + 1, &rest, &r);
        if (status == LITRYN_OK)
        {
            status = exact_line(b, di, start, prefix, lines, &joined, &j);
        }
    }
    *ok = a && r && j;
    if (*ok)
    {
        *tail = compressed(b, &rest);
        *gain = compressed(b, &joined) - compressed(b, &head) - *tail;
        *hang = joined.facts[0].target_advance - head.facts[0].target_advance;
        *split = overflow(b, &head) + overflow(b, &rest) > overflow(b, &joined) + 1;
    }
    litryn_compose_prefix_destroy(head.composed.prefix);
    litryn_compose_prefix_destroy(a ? rest.composed.prefix : NULL);
    litryn_compose_prefix_destroy(joined.composed.prefix);
    return status;
}

litryn_result litryn_optimizer_oracle_facts(builder *b, size_t ci, size_t start,
                                            const litryn_compose_prefix *prefix, size_t lines,
                                            const evaluated *edge)
{
    saved_report saved;
    enter(b, &saved);
    evaluated exact;
    bool ok = false;
    const litryn_result status = exact_line(b, ci, start, prefix, lines, &exact, &ok);
    const litryn_justification_line *f = &edge->facts[0];
    const litryn_justification_line *e = &exact.facts[0];
    const litryn_paragraph_optimizer_request *q = b->request;
    const bool differs =
        ok &&
        (f->effective_natural_advance != e->effective_natural_advance ||
         f->total_shrink != e->total_shrink || f->total_stretch != e->total_stretch ||
         (q->expansion_policy && (edge->expansion[0].shrink != exact.expansion[0].shrink ||
                                  edge->expansion[0].stretch != exact.expansion[0].stretch)) ||
         (q->tracking_policy && (edge->tracking[0].shrink != exact.tracking[0].shrink ||
                                 edge->tracking[0].stretch != exact.tracking[0].stretch)) ||
         (q->fitting &&
          (f->optical_left != e->optical_left || f->optical_right != e->optical_right ||
           f->target_advance != e->target_advance)));
    litryn_compose_prefix_destroy(exact.composed.prefix);
    leave(b, &saved, 0, 0, 0, 0);
    b->report.interactive.retirement_oracle_fast_lines += ok;
    b->report.interactive.retirement_oracle_mismatches += differs;
    return status;
}

/* A discharge at di by the midpoint group at mi, for a group retired there (start and state j),
 * composed exactly: the retired line's overflow there exceeds the split's, and neither the
 * discharge's estimate nor, where the line from the midpoint is indexed (fast), the midpoint's
 * (joined) is more than what it stands for. A line from the midpoint starting inside a LEFT patch
 * is reshaped, so the indexed widths the midpoint reads do not add up there: its discharge
 * composes it exactly instead. The longer line may have less than both by `lost`. */
static litryn_result discharge(builder *b, size_t j, size_t start, size_t mi, size_t di, bool fast,
                               litryn_layout_unit estimate, litryn_layout_unit joined,
                               litryn_layout_unit lost)
{
    const state *s = &((const state *)b->states.data)[j];
    saved_report saved;
    enter(b, &saved);
    bool ok = false, split = false;
    litryn_layout_unit gain = 0;
    litryn_layout_unit tail = 0;
    litryn_layout_unit hang = 0;
    const litryn_result status =
        exchange(b, start, s->prefix, s->lines, mi, di, &ok, &gain, &tail, &hang, &split);
    /* A fast discharge holds the material of a line from the midpoint (its estimate), more than the
     * joined line may fall short by at the midpoint (joined, where below zero); a patch's line
     * fits, so its longer line must be strictly wider than the retired one (its estimate, the
     * difference). Either is less what protrusion lets the longer line hang beyond the head. Parts
     * measured apart sum to within one unit of the whole in real faces (RETIREMENT_MARGIN), so a
     * failure or an overstated estimate is one by more than that; the split's overflows must not
     * exceed the retired line's. */
    const litryn_layout_unit wider = gain + tail;
    leave(b, &saved, ok,
          ok && (split || (fast ? tail - hang + (gain < 0 ? gain : 0) <= 0 : wider - hang <= 0)),
          ok && (fast ? estimate > tail - hang + 1 || joined > gain + lost + 1
                      : estimate > wider - hang + 1),
          ok && !fast);
    return status;
}

litryn_result litryn_optimizer_oracle_discharges(builder *b,
                                                 const litryn_optimizer_oracle_retired *retired,
                                                 size_t count, size_t start, size_t ci, bool fast,
                                                 litryn_layout_unit estimate,
                                                 litryn_layout_unit lost)
{
    for (size_t k = 0; b->options.retirement_oracle && k < count; ++k)
    {
        const candidate *m = litryn_optimizer_candidate_at(b, retired[k].midpoint);
        if (m->line.consumed_boundary == start)
        {
            TRY(discharge(b, retired[k].state, retired[k].byte, retired[k].midpoint, ci, fast,
                          estimate, retired[k].joined, lost));
        }
    }
    return LITRYN_OK;
}
