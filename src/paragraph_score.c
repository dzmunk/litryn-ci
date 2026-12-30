#include "paragraph_score.h"
#include "paragraph_optimizer_internal.h"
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

#include "integer_ratio.h"

static litryn_result add_score(litryn_u64 a, litryn_u64 b, litryn_u64 *out)
{
    if (b > UINT64_MAX - a)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a + b;
    return LITRYN_OK;
}

static litryn_result difference(litryn_layout_unit a, litryn_layout_unit b, litryn_layout_unit *out)
{
    if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = a - b;
    return LITRYN_OK;
}

static litryn_result square(litryn_u64 value, litryn_u64 *out)
{
    if (value && value > UINT64_MAX / value)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = value * value;
    return LITRYN_OK;
}

litryn_result litryn_paragraph_badness(litryn_u64 required, litryn_u64 capacity,
                                       litryn_layout_unit target, litryn_u32 *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!required)
    {
        *out = 0;
        return LITRYN_OK;
    }
    if (capacity && required / capacity < 5)
    {
        litryn_u64 ratio;
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio(required, 65536, capacity, &ratio, &remainder));
        /* ratio < 5*65536, so 100*ratio^3 < 3.52e18 < UINT64_MAX. */
        const litryn_u64 bad = 100 * ratio * ratio * ratio / UINT64_C(281474976710656);
        if (bad < 10000)
        {
            *out = (litryn_u32)bad;
            return LITRYN_OK;
        }
    }
    /* Saturated (PARAGRAPH_OPTIMIZATION "Saturated lines"): from 10000 where the cubic reaches it,
     * the demand at the least ratio that does, upward in proportion to the demand beyond that, as a
     * share of the target, to LITRYN_PARAGRAPH_BADNESS_MAX at a whole target. */
    litryn_u64 saturation = 0;
    if (capacity)
    {
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio(capacity, LITRYN_PARAGRAPH_SATURATION_RATIO, 65536,
                                         &saturation, &remainder));
        saturation += remainder != 0;
    }
    const litryn_u64 band = LITRYN_PARAGRAPH_BADNESS_MAX - 10000u;
    const litryn_u64 beyond = required > saturation ? required - saturation : 0;
    litryn_u64 share = band;
    if (target > 0 && beyond < (litryn_u64)target)
    {
        litryn_u64 remainder;
        TRY(litryn_integer_product_ratio(beyond, band, (litryn_u64)target, &share, &remainder));
    }
    *out = (litryn_u32)(10000u + share);
    return LITRYN_OK;
}

litryn_result litryn_paragraph_ragged_demerits(litryn_u64 shortfall, litryn_u64 measure,
                                               litryn_u32 line_penalty, litryn_u64 *whole,
                                               litryn_u32 *parts)
{
    if (!whole || !parts || !shortfall || shortfall > measure)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* q = ceil(65536 s / m) in [1, 65536], so 100 q^3 <= 100 * 2^48 and the fine badness
     * ceil(100 q^3 / 2^32) is at most 100 * 65536. */
    litryn_u64 q;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio(shortfall, LITRYN_PARAGRAPH_DEMERIT_PARTS, measure, &q,
                                     &remainder));
    q += remainder != 0;
    const litryn_u64 cube = 100 * q * q * q;
    const litryn_u64 fine = (cube >> 32) + ((cube & UINT64_C(0xffffffff)) != 0);
    /* (p + b)^2 = p^2 + 2pb + b^2, b = fine / 65536: the last two in 65536ths, b^2 rounded up. */
    litryn_u64 extra;
    TRY(square(fine, &extra));
    extra = (extra >> 16) + ((extra & 0xffffu) != 0);
    const litryn_u64 linear = 2 * (litryn_u64)line_penalty;
    if (fine && linear > UINT64_MAX / fine)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(add_score(extra, linear * fine, &extra));
    litryn_u64 base;
    TRY(square(line_penalty, &base));
    TRY(add_score(base, extra >> 16, whole));
    *parts = (litryn_u32)(extra & 0xffffu);
    return LITRYN_OK;
}

/* Adds whole demerits and 65536ths to a state's score, carrying the parts. */
static litryn_result add_demerits(state *next, litryn_u64 whole, litryn_u32 parts)
{
    litryn_u32 sum = next->parts + parts;
    if (sum >= LITRYN_PARAGRAPH_DEMERIT_PARTS)
    {
        sum -= LITRYN_PARAGRAPH_DEMERIT_PARTS;
        TRY(add_score(whole, 1, &whole));
    }
    TRY(add_score(next->score, whole, &next->score));
    next->parts = sum;
    return LITRYN_OK;
}

/* A last or forced line is ragged, unless its paragraph justifies it too (`full-justify`):
 * nonempty, it is then scored and adjusted as a soft line is. */
static bool line_ends(const builder *b, const litryn_line_compose_line *physical)
{
    return physical->end != LITRYN_LINEFLOW_SOFT_WRAP &&
           !(b->request->justify_last && !b->request->start_aligned && physical->display_length);
}

/* Whether a line takes the width it lacks or has too much from its ranges. Capacity is not applied
 * to final, forced or start-aligned lines, even when they are overfull. */
static bool line_adjusts(const builder *b, const litryn_line_compose_line *physical)
{
    return !b->request->start_aligned && !line_ends(b, physical) && physical->display_length;
}

litryn_result litryn_optimizer_line_least(const builder *b, const evaluated *e, size_t k,
                                          litryn_layout_unit *out)
{
    const litryn_justification_line *facts = &e->facts[k];
    const litryn_line_compose_line *physical = &e->lines[k];
    litryn_layout_unit least = facts->effective_natural_advance;
    if (b->request->fitting)
    {
        litryn_layout_unit hang;
        TRY(difference(facts->target_advance, physical->max_inline_advance, &hang));
        TRY(difference(least, hang, &least));
    }
    if (line_adjusts(b, physical))
    {
        TRY(difference(least, facts->total_shrink, &least));
        TRY(b->request->expansion_policy ? difference(least, e->expansion[k].shrink, &least)
                                         : LITRYN_OK);
        TRY(b->request->tracking_policy ? difference(least, e->tracking[k].shrink, &least)
                                        : LITRYN_OK);
    }
    *out = least > 1 ? least : 1;
    return LITRYN_OK;
}

void litryn_optimizer_line_left(const litryn_paragraph_optimizer_line *l,
                                litryn_paragraph_expansion_line *x,
                                litryn_paragraph_tracking_line *t)
{
    t->post_residual = l->leaves ? l->fitting_target - l->final_advance : 0;
    x->post_residual = t->post_residual + t->applied;
}

/* What a ragged soft line may leave empty of its target within tolerance. */
static litryn_u64 rag(const builder *b, litryn_layout_unit target)
{
    const litryn_layout_unit zone = b->request->scoring.hyphenate_zone;
    return zone > 0 ? (litryn_u64)zone : target > 0 ? (litryn_u64)target / 4 : 0;
}

litryn_layout_unit litryn_optimizer_shortest(const builder *b, litryn_layout_unit measure,
                                             unsigned *widening)
{
    const bool ragged = b->request->start_aligned;
    *widening = 0;
    if (b->pass == LITRYN_OPTIMIZER_PASS_ANY || (ragged && b->request->scoring.balance))
    {
        return 0;
    }
    const unsigned times = b->pass == LITRYN_OPTIMIZER_PASS_WITHIN ? 1 : 2;
    if (!ragged)
    {
        *widening = times;
        return measure;
    }
    const litryn_u64 allowed = rag(b, measure);
    /* Twice a quarter, rounded down each time, grows by two where the target grows by one. */
    return allowed < (litryn_u64)measure / times
               ? measure - (litryn_layout_unit)(times * allowed) - (times - 1)
               : 0;
}

litryn_result litryn_optimizer_score_line(builder *b, const candidate *c,
                                          const litryn_justification_line *facts,
                                          const litryn_line_compose_line *physical,
                                          const litryn_paragraph_expansion_line *expansion,
                                          const litryn_paragraph_tracking_line *tracking,
                                          state *next, size_t index)
{
    if (index >= 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_paragraph_optimizer_line *r = &next->records[index];
    r->selected = c->line;
    r->selected.logical_start = physical->logical_start;
    r->selected.visible_end = physical->logical_start + physical->logical_length;
    r->selected.consumed_boundary = physical->consumed_boundary;
    r->selected.end = physical->end;
    r->selected.continuation = index != 0;
    /* The uniform search of a paragraph set free is at its own measures, whatever its lines'
     * regions. */
    const bool physical_measure =
        b->request->line_measure_count || (b->request->flow && !b->selecting);
    if (physical_measure)
    {
        r->selected.measure = physical->max_inline_advance;
    }
    r->natural_advance = facts->natural_advance;
    r->effective_natural_advance = facts->effective_natural_advance;
    r->stretch = facts->total_stretch;
    r->shrink = facts->total_shrink;
    TRY(difference(facts->effective_natural_advance, facts->natural_advance, &r->suppression));
    /* NULL fitting retains the legacy scorer's request-wide target contract,
     * including direct arithmetic oracles with no derived target field. */
    r->fitting_target = b->request->fitting ? facts->target_advance
                        : physical_measure  ? physical->max_inline_advance
                        : b->paragraph_indent || b->first_indent || b->free_measure
                            ? (index ? b->following_measure : b->search_measure)
                            : b->request->max_inline_advance;
    r->optical_left = facts->optical_left;
    r->optical_right = facts->optical_right;
    r->optically_fitted = facts->optically_fitted;
    r->optical_justify = facts->optical_justify;
    litryn_layout_unit demand;
    TRY(difference(r->fitting_target, facts->effective_natural_advance, &demand));
    if (demand == INT64_MIN)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool shrink = demand < 0;
    const bool terminal = line_ends(b, physical);
    litryn_u64 required = (litryn_u64)(shrink ? -demand : demand);
    litryn_u64 capacity = (litryn_u64)(shrink ? r->shrink : r->stretch);
    const litryn_u64 space_capacity = capacity;
    /* A justified line takes the width it lacks or has too much from every range it has, and its
     * fit and badness are measured against them all (TEXT_COMPOSITION "Justification ranges"):
     * glyph scaling first, within its capacity, then word spacing, then letter spacing. */
    const bool adjusts = line_adjusts(b, physical);
    r->empty = !physical->display_length;
    litryn_paragraph_expansion_line *x = &next->expansion_records[index];
    litryn_paragraph_tracking_line *t = &next->tracking_records[index];
    litryn_u64 scaled = 0;
    litryn_u64 spaced = 0;
    if (b->request->expansion_policy)
    {
        *x = *expansion;
        if (adjusts)
        {
            const litryn_u64 available = (litryn_u64)(shrink ? x->shrink : x->stretch);
            scaled = required < available ? required : available;
            TRY(add_score(capacity, available, &capacity));
            if (scaled)
            {
                TRY(litryn_paragraph_badness(scaled, available, r->fitting_target, &x->badness));
                litryn_u64 multiplier = b->request->scoring.font_expansion_badness_demerits;
                if (x->badness && multiplier > UINT64_MAX / x->badness)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                x->demerits = multiplier * x->badness;
            }
        }
    }
    if (adjusts)
    {
        spaced = required - scaled < space_capacity ? required - scaled : space_capacity;
    }
    if (b->request->expansion_policy && adjusts)
    {
        x->applied = shrink ? -(int64_t)scaled : (int64_t)scaled;
    }
    if (b->request->tracking_policy)
    {
        *t = *tracking;
        if (adjusts)
        {
            const litryn_u64 available = (litryn_u64)(shrink ? t->shrink : t->stretch);
            const litryn_u64 remaining = required - scaled - spaced;
            const litryn_u64 used = remaining < available ? remaining : available;
            t->applied = shrink ? -(int64_t)used : (int64_t)used;
            TRY(add_score(capacity, available, &capacity));
            if (used)
            {
                TRY(litryn_paragraph_badness(used, available, r->fitting_target, &t->badness));
                litryn_u64 multiplier = b->request->scoring.tracking_badness_demerits;
                if (t->badness && multiplier > UINT64_MAX / t->badness)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                t->demerits = multiplier * t->badness;
            }
        }
    }
    const litryn_u64 used = !adjusts ? 0 : required < capacity ? required : capacity;
    r->final_advance = facts->effective_natural_advance + (shrink ? -(int64_t)used : (int64_t)used);
    /* Identity refinement children retain physical residuals on start-aligned
     * soft lines. They apply no adjustment and contribute no aesthetic cost. */
    r->leaves = adjusts || (b->request->start_aligned && !terminal);
    litryn_optimizer_line_left(r, x, t);
    r->overflow = shrink ? required - used : 0;
    /* Its tolerance (PARAGRAPH_OPTIMIZATION "Tolerance passes"): the stretch a justified soft line
     * needs against what its ranges give, a ragged soft line's shortfall against its rag zone,
     * except in a balanced paragraph, whose lines are as short as evenness makes them. */
    r->tolerance =
        r->overflow ? LITRYN_PARAGRAPH_BEYOND_TOLERANCE : LITRYN_PARAGRAPH_WITHIN_TOLERANCE;
    if (!r->overflow && !shrink && required && physical->display_length && !terminal &&
        !(b->request->scoring.balance && b->request->start_aligned))
    {
        const litryn_u64 allowed = b->request->start_aligned ? rag(b, r->fitting_target) : capacity;
        r->tolerance = required <= allowed             ? LITRYN_PARAGRAPH_WITHIN_TOLERANCE
                       : required - allowed <= allowed ? LITRYN_PARAGRAPH_WIDENED_TOLERANCE
                                                       : LITRYN_PARAGRAPH_BEYOND_TOLERANCE;
    }
    /* Start-aligned soft lines penalize shortness against their own measure,
     * without treating whitespace as adjustable capacity or changing output. */
    if (b->request->start_aligned && !shrink)
    {
        capacity = (litryn_u64)r->fitting_target;
    }
    r->fitness = LITRYN_PARAGRAPH_DECENT;
    if (required && !(terminal && !shrink))
    {
        TRY(litryn_paragraph_badness(required, capacity, r->fitting_target, &r->badness));
        /* A justified last or forced line (`full-justify`) that cannot fill its measure costs
         * one saturated line, 10000, however short it stops: the shortness stays on that line
         * rather than moving to an earlier one, where the saturated band would cost more
         * (PARAGRAPH_OPTIMIZATION "Justified last lines"). */
        if (!shrink && physical->end != LITRYN_LINEFLOW_SOFT_WRAP && r->badness > 10000)
        {
            r->badness = 10000;
        }
        if (shrink)
        {
            r->fitness =
                required <= capacity / 2 ? LITRYN_PARAGRAPH_DECENT : LITRYN_PARAGRAPH_TIGHT;
        }
        else
        {
            r->fitness = required <= capacity / 2 ? LITRYN_PARAGRAPH_DECENT
                         : required <= capacity   ? LITRYN_PARAGRAPH_LOOSE
                                                  : LITRYN_PARAGRAPH_VERY_LOOSE;
        }
        /* What word spacing leaves: glyph scaling's share and anything past the ranges. */
        const litryn_u64 remaining =
            adjusts ? required - spaced
                    : required - (required < space_capacity ? required : space_capacity);
        r->residual = b->request->start_aligned ? 0
                      : shrink                  ? -(int64_t)remaining
                                                : (int64_t)remaining;
    }
    bool automatic = c->line.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    r->discretionary = index == 0 && !c->mandatory && (automatic || c->authored);
    const litryn_paragraph_scoring *s = &b->request->scoring;
    /* A break inside inline maths takes TeX's penalty there (math_parse.h), in TeX's units. */
    r->break_penalty = !r->discretionary ? (index == 0 && !c->mandatory ? c->penalty : 0)
                       : automatic       ? s->automatic_hyphenation_penalty
                                         : s->authored_discretionary_penalty;
    /* A start-aligned soft line's shortfall costs (line penalty + badness)^2 unrounded, to a
     * 65536th: a line left short always costs more than a fuller one (PARAGRAPH_OPTIMIZATION
     * "Ragged lines"). */
    r->line_demerit_parts = 0;
    /* A balanced paragraph's last and forced lines are scored as its soft lines are, and each of
     * its lines costs more than any reflow of them does (`balance-lines`). */
    const bool balanced = s->balance && b->request->start_aligned;
    if (b->request->start_aligned && (!terminal || balanced) && !shrink && required &&
        r->fitting_target > 0 && required <= (litryn_u64)r->fitting_target)
    {
        TRY(litryn_paragraph_ragged_demerits(required, (litryn_u64)r->fitting_target,
                                             s->line_penalty, &r->line_demerits,
                                             &r->line_demerit_parts));
    }
    else
    {
        TRY(square((litryn_u64)s->line_penalty + r->badness, &r->line_demerits));
    }
    if (balanced)
    {
        /* It evens its lines by moving words, breaking one only where that saves a line. */
        TRY(add_score(
            r->line_demerits,
            LITRYN_PARAGRAPH_BALANCE_DEMERITS +
                (r->discretionary && automatic ? LITRYN_PARAGRAPH_BALANCE_HYPHEN_DEMERITS : 0),
            &r->line_demerits));
    }
    litryn_u64 penalty;
    TRY(square(r->break_penalty, &penalty));
    TRY(add_score(r->line_demerits, penalty, &r->line_demerits));
    int difference = (int)r->fitness - (int)next->fitness;
    if (difference > 1 || difference < -1)
    {
        TRY(add_score(r->line_demerits, s->adjacent_fitness_demerits, &r->line_demerits));
    }
    /* A line ending in a hyphen: at a discretionary break, or after a hard hyphen or en dash. */
    const bool hyphenated = r->discretionary || (index == 0 && c->hyphen_end);
    if (next->discretionary && hyphenated)
    {
        TRY(add_score(r->line_demerits, s->double_discretionary_demerits, &r->line_demerits));
    }
    if (index == 0 && c->terminal && next->discretionary)
    {
        TRY(add_score(r->line_demerits, s->final_discretionary_demerits, &r->line_demerits));
    }
    TRY(add_score(r->line_demerits, x->demerits, &r->line_demerits));
    TRY(add_score(r->line_demerits, t->demerits, &r->line_demerits));
    TRY(litryn_optimizer_line_after(b, r, next));
    next->discretionary = hyphenated;
    return LITRYN_OK;
}

litryn_result litryn_optimizer_line_after(const builder *b, litryn_paragraph_optimizer_line *l,
                                          state *next)
{
    TRY(add_score(next->overflow, l->overflow, &next->overflow));
    TRY(add_demerits(next, l->line_demerits, l->line_demerit_parts));
    l->cumulative_overflow = next->overflow;
    l->cumulative_demerits = next->score;
    l->cumulative_demerit_parts = next->parts;
    next->tolerance = l->tolerance > next->tolerance ? l->tolerance : next->tolerance;
    next->fitness = l->fitness;
    next->discretionary = l->discretionary;
    /* The run of lines ending in a hyphen, which a limit bars beyond (saturated there: a longer
     * run bars the same); none counted without one. */
    const litryn_u32 limit = b->request->scoring.hyphenate_limit;
    if (limit)
    {
        next->hyphens = !l->discretionary ? 0 : next->hyphens < limit ? next->hyphens + 1 : limit;
    }
    if (next->lines == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++next->lines;
    next->discretionaries += l->discretionary;
    next->automatic +=
        l->discretionary && l->selected.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION;
    return LITRYN_OK;
}

bool litryn_optimizer_precedes(const builder *b, size_t p, size_t q)
{
    const state *states = b->states.data;
    if (b->request->start_aligned && p < b->states.length && q < b->states.length &&
        states[p].candidate != states[q].candidate)
    {
        return states[p].candidate > states[q].candidate;
    }
    return p < q;
}

bool litryn_optimizer_better(const builder *b, const state *a, const state *z)
{
    if (a->overflow != z->overflow)
    {
        return a->overflow < z->overflow;
    }
    if (a->score != z->score)
    {
        return a->score < z->score;
    }
    if (a->parts != z->parts)
    {
        return a->parts < z->parts;
    }
    if (a->automatic != z->automatic)
    {
        return a->automatic < z->automatic;
    }
    if (a->discretionaries != z->discretionaries)
    {
        return a->discretionaries < z->discretionaries;
    }
    if (a->lines != z->lines)
    {
        return a->lines < z->lines;
    }
    /* Where a paragraph set free stands has no part in its breaks. */
    if (!b->free_measure)
    {
        if (a->cursor.region != z->cursor.region)
        {
            return a->cursor.region < z->cursor.region;
        }
        if (a->cursor.used != z->cursor.used)
        {
            return a->cursor.used < z->cursor.used;
        }
        if (a->cursor.area != z->cursor.area)
        {
            return a->cursor.area < z->cursor.area;
        }
        if (a->cursor.pending != z->cursor.pending)
        {
            return a->cursor.pending > z->cursor.pending;
        }
    }
    /* Ragged ties go to the fuller line (PARAGRAPH_OPTIMIZATION "Ragged lines"): the line
     * composer's candidates share their start, so the later end; the paragraph search's states end
     * alike, so the later start, the lines before having set more. */
    return a->predecessor == z->predecessor
               ? b->request->start_aligned && a->candidate > z->candidate
               : litryn_optimizer_precedes(b, a->predecessor, z->predecessor);
}
