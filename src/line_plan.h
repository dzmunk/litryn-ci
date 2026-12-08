#ifndef LITRYN_LINE_PLAN_H
#define LITRYN_LINE_PLAN_H
#include "lineflow.h"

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

typedef struct litryn_line_plan
{
    const litryn_linebreak_result *linebreak;
    const litryn_line_plan_line *lines;
    size_t line_count;
} litryn_line_plan;
#endif
