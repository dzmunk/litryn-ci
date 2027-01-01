#ifndef LITRYN_LINE_PLAN_H
#define LITRYN_LINE_PLAN_H
#include "lineflow.h"
#include "record_ids.h"

typedef enum litryn_line_plan_break_source
{
    LITRYN_LINE_PLAN_BASE_OPPORTUNITY = 0,
    LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION
} litryn_line_plan_break_source;

/* Value-only selected line. Its break is the opportunity of its paragraph at consumed_boundary or,
 * an automatic one, the hyphenation candidate there; only the optimizer authorizes those.
 * continuation identifies a required terminal forced/display-only trailing line, sharing the
 * preceding terminal opportunity, not a fabricated break. */
typedef struct litryn_line_plan_line
{
    size_t paragraph, logical_start, visible_end, consumed_boundary;
    litryn_lineflow_end end;
    litryn_line_plan_break_source source;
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
    const litryn_typesetting_result *typesetting;
    /* Plain plans supply a packed array, an optimizer a borrowed reader of its result. */
    const litryn_line_plan_line *lines;
    size_t line_count;
    size_t paragraph_count; /* It has the lines of so many first paragraphs, zero for all. */
    litryn_line_selection (*read)(const void *, size_t);
    const void *user;
} litryn_line_plan;

static inline bool litryn_line_plan_valid(const litryn_line_plan *plan)
{
    if (plan->read)
    {
        return !plan->lines && plan->user;
    }
    return !plan->user && (!plan->line_count || plan->lines) &&
           plan->line_count <= SIZE_MAX / sizeof(*plan->lines);
}

static inline litryn_line_selection litryn_line_plan_at(const litryn_line_plan *plan, size_t k)
{
    return plan->read ? plan->read(plan->user, k) : (litryn_line_selection){.line = plan->lines[k]};
}
#endif
