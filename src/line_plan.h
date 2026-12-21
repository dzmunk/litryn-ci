#ifndef LITRYN_LINE_PLAN_H
#define LITRYN_LINE_PLAN_H
#include "lineflow.h"
#include "record_ids.h"

typedef enum litryn_line_plan_break_source
{
    LITRYN_LINE_PLAN_BASE_OPPORTUNITY = 0,
    LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
} litryn_line_plan_break_source;

/* Value-only selected line. Automatic source_index refers to the optimizer's
 * borrowed hyphenation result; only the optimizer authorizes those records.
 * continuation identifies a required terminal forced/display-only trailing line,
 * sharing the preceding terminal opportunity, not a fabricated break. */
typedef struct litryn_line_plan_line
{
    size_t paragraph, logical_start, visible_end, consumed_boundary;
    litryn_lineflow_end end;
    litryn_line_plan_break_source source;
    size_t source_index, word_start, word_length;
    bool continuation;
    /* Zero uses the request's uniform measure. Positive values select this
     * physical line's exact native measure; negative values are invalid. */
    litryn_layout_unit measure;
} litryn_line_plan_line;

/* A selected break and the identity of the very same line. */
typedef struct litryn_line_selection
{
    litryn_line_plan_line line;
    litryn_line_origin origin;
} litryn_line_selection;

typedef struct litryn_line_plan
{
    const litryn_linebreak_result *linebreak;
    /* Plain plans supply a packed array. An optimizer supplies a borrowed
     * reader over [first,first+line_count) in its current result. */
    const litryn_line_plan_line *lines;
    size_t line_count;
    litryn_line_selection (*read)(const void *, size_t);
    const void *user;
    size_t first;
} litryn_line_plan;

static inline bool litryn_line_plan_valid(const litryn_line_plan *plan)
{
    if (plan->read)
    {
        return !plan->lines && plan->user && plan->line_count <= SIZE_MAX - plan->first;
    }
    return !plan->user && !plan->first && (!plan->line_count || plan->lines) &&
           plan->line_count <= SIZE_MAX / sizeof(*plan->lines);
}

static inline litryn_line_selection litryn_line_plan_at(const litryn_line_plan *plan, size_t k)
{
    return plan->read ? plan->read(plan->user, plan->first + k)
                      : (litryn_line_selection){.line = plan->lines[k]};
}
#endif
