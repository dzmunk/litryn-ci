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

litryn_result litryn_paragraph_badness(litryn_u64 required, litryn_u64 capacity, litryn_u32 *out)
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
    if (!capacity || required / capacity >= 5)
    {
        *out = 10000;
        return LITRYN_OK;
    }
    litryn_u64 ratio;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio(required, 65536, capacity, &ratio, &remainder));
    /* ratio < 5*65536, so 100*ratio^3 < 3.52e18 < UINT64_MAX. */
    litryn_u64 bad = 100 * ratio * ratio * ratio / UINT64_C(281474976710656);
    *out = (litryn_u32)(bad > 10000 ? 10000 : bad);
    return LITRYN_OK;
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
    /* Uniform-flow break selection scores against the request's uniform measure. */
    const bool physical_measure =
        b->request->line_measure_count || (b->request->flow && !b->forced_capture);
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
                        : b->paragraph_indent || b->first_indent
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
    const bool terminal = physical->end != LITRYN_LINEFLOW_SOFT_WRAP;
    const bool ragged = terminal || b->request->start_aligned;
    litryn_u64 required = (litryn_u64)(shrink ? -demand : demand);
    litryn_u64 capacity = (litryn_u64)(shrink ? r->shrink : r->stretch);
    litryn_u64 space_capacity = capacity;
    litryn_paragraph_expansion_line *x = &next->expansion_records[index];
    if (b->request->expansion_policy)
    {
        *x = *expansion;
        if (!ragged && physical->display_length)
        {
            litryn_u64 available = (litryn_u64)(shrink ? x->shrink : x->stretch);
            litryn_u64 remaining = required - (required < capacity ? required : capacity);
            litryn_u64 used = remaining < available ? remaining : available;
            x->applied = shrink ? -(int64_t)used : (int64_t)used;
            x->post_residual = shrink ? -(int64_t)(remaining - used) : (int64_t)(remaining - used);
            if (used)
            {
                TRY(litryn_paragraph_badness(used, available, &x->badness));
                litryn_u64 multiplier = b->request->scoring.font_expansion_badness_demerits;
                if (x->badness && multiplier > UINT64_MAX / x->badness)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                x->demerits = multiplier * x->badness;
            }
            if (required > capacity)
            {
                TRY(add_score(capacity, available, &capacity));
            }
        }
    }
    litryn_paragraph_tracking_line *t = &next->tracking_records[index];
    if (b->request->tracking_policy)
    {
        *t = *tracking;
        if (!ragged && physical->display_length)
        {
            litryn_u64 available = (litryn_u64)(shrink ? t->shrink : t->stretch);
            litryn_u64 remaining = required - (required < capacity ? required : capacity);
            litryn_u64 used = remaining < available ? remaining : available;
            t->applied = shrink ? -(int64_t)used : (int64_t)used;
            t->post_residual = shrink ? -(int64_t)(remaining - used) : (int64_t)(remaining - used);
            if (used)
            {
                TRY(litryn_paragraph_badness(used, available, &t->badness));
                litryn_u64 multiplier = b->request->scoring.tracking_badness_demerits;
                if (t->badness && multiplier > UINT64_MAX / t->badness)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                t->demerits = multiplier * t->badness;
            }
            if (required > capacity)
            {
                TRY(add_score(capacity, available, &capacity));
            }
        }
    }
    /* Identity refinement children retain physical residuals on start-aligned
     * soft lines. They apply no adjustment and contribute no aesthetic cost. */
    if (b->request->start_aligned && !terminal)
    {
        x->post_residual = demand;
        t->post_residual = demand;
    }
    if (b->request->selection == LITRYN_PARAGRAPH_SELECTION_FIT_FIRST)
    {
        /* The ordinary services adjust only nonempty soft lines. Capacity is
         * not applied to final/forced lines, even when they are overfull. */
        litryn_u64 used =
            !ragged && physical->display_length ? (required < capacity ? required : capacity) : 0;
        r->final_advance =
            facts->effective_natural_advance + (shrink ? -(int64_t)used : (int64_t)used);
        r->overflow = shrink ? required - used : 0;
        TRY(add_score(next->overflow, r->overflow, &next->overflow));
        r->cumulative_overflow = next->overflow;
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
        TRY(litryn_paragraph_badness(required, capacity, &r->badness));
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
        litryn_u64 remaining = required - (required < space_capacity ? required : space_capacity);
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
    TRY(square((litryn_u64)s->line_penalty + r->badness, &r->line_demerits));
    litryn_u64 penalty;
    TRY(square(r->break_penalty, &penalty));
    TRY(add_score(r->line_demerits, penalty, &r->line_demerits));
    int difference = (int)r->fitness - (int)next->fitness;
    if (difference > 1 || difference < -1)
    {
        TRY(add_score(r->line_demerits, s->adjacent_fitness_demerits, &r->line_demerits));
    }
    if (next->discretionary && r->discretionary)
    {
        TRY(add_score(r->line_demerits, s->double_discretionary_demerits, &r->line_demerits));
    }
    if (index == 0 && c->terminal && next->discretionary)
    {
        TRY(add_score(r->line_demerits, s->final_discretionary_demerits, &r->line_demerits));
    }
    TRY(add_score(r->line_demerits, x->demerits, &r->line_demerits));
    TRY(add_score(r->line_demerits, t->demerits, &r->line_demerits));
    TRY(add_score(next->score, r->line_demerits, &next->score));
    r->cumulative_demerits = next->score;
    next->fitness = r->fitness;
    next->discretionary = r->discretionary;
    if (next->lines == SIZE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++next->lines;
    next->discretionaries += r->discretionary;
    next->automatic += r->discretionary && automatic;
    return LITRYN_OK;
}

bool litryn_optimizer_better(const state *a, const state *z)
{
    if (a->overflow != z->overflow)
    {
        return a->overflow < z->overflow;
    }
    if (a->score != z->score)
    {
        return a->score < z->score;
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
    return a->predecessor < z->predecessor;
}
