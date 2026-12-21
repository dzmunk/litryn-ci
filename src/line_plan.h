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

typedef struct litryn_line_plan
{
    const litryn_linebreak_result *linebreak;
    /* Each record begins with its selected line. Zero stride denotes a packed
     * array of lines. A nonzero origin_offset names the record's origin. */
    const void *lines;
    size_t line_count, stride, origin_offset;
} litryn_line_plan;

static inline bool litryn_line_plan_valid(const litryn_line_plan *plan)
{
    const size_t stride = plan->stride ? plan->stride : sizeof(litryn_line_plan_line);
    const size_t offset = plan->origin_offset;
    return (!plan->line_count || plan->lines) && stride >= sizeof(litryn_line_plan_line) &&
           !(stride % _Alignof(litryn_line_plan_line)) && plan->line_count <= SIZE_MAX / stride &&
           (!offset ||
            (offset >= sizeof(litryn_line_plan_line) && offset <= stride &&
             sizeof(litryn_line_origin) <= stride - offset &&
             !(offset % _Alignof(litryn_line_origin)) && !(stride % _Alignof(litryn_line_origin))));
}

/* Borrowed records, checked at entry. The caller supplies an aligned array. */
static inline const litryn_line_plan_line *litryn_line_plan_at(const litryn_line_plan *plan,
                                                               size_t k)
{
    const size_t stride = plan->stride ? plan->stride : sizeof(litryn_line_plan_line);
    const unsigned char *records = plan->lines;
    return (const litryn_line_plan_line *)(const void *)(records + k * stride);
}

static inline litryn_line_origin litryn_line_plan_origin(const litryn_line_plan *plan, size_t k)
{
    const unsigned char *records = plan->lines;
    return plan->origin_offset
               ? *(const litryn_line_origin *)(const void *)(records + k * plan->stride +
                                                             plan->origin_offset)
               : (litryn_line_origin){0};
}
#endif
