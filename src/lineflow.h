#ifndef LITRYN_LINEFLOW_H
#define LITRYN_LINEFLOW_H

#include "layout_unit.h"
#include "linebreak.h"

#define LITRYN_LINEFLOW_NONE SIZE_MAX

typedef enum litryn_lineflow_outcome
{
    LITRYN_LINEFLOW_READY = 0,
    LITRYN_LINEFLOW_RESHAPE_REQUIRED,
    LITRYN_LINEFLOW_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY
} litryn_lineflow_outcome;

typedef enum litryn_lineflow_reshape_reason
{
    LITRYN_LINEFLOW_UNSAFE_SHAPING = 0,
    LITRYN_LINEFLOW_SOFT_HYPHEN
} litryn_lineflow_reshape_reason;

typedef enum litryn_lineflow_end
{
    LITRYN_LINEFLOW_SOFT_WRAP = 0,
    LITRYN_LINEFLOW_HARD_BREAK = 1,
    LITRYN_LINEFLOW_PARAGRAPH_END =
        3 /* Line-end values enter the optimizer's fixed fingerprints. */
} litryn_lineflow_end;

/* A trailing hard break ends its own line. The paragraph ends on the empty line after it. */
static inline litryn_lineflow_end litryn_lineflow_end_of(const litryn_linebreak_opportunity *o)
{
    return o->hard_break ? LITRYN_LINEFLOW_HARD_BREAK
           : o->terminal ? LITRYN_LINEFLOW_PARAGRAPH_END
                         : LITRYN_LINEFLOW_SOFT_WRAP;
}

typedef struct litryn_lineflow_request
{
    const litryn_linebreak_result *linebreak;
    litryn_layout_unit max_inline_advance; /* Positive; one horizontal measure. */
} litryn_lineflow_request;

typedef struct litryn_lineflow_paragraph
{
    size_t input_paragraph, first_line, line_count;
} litryn_lineflow_paragraph;

typedef struct litryn_lineflow_line
{
    size_t paragraph, logical_start, logical_length, consumed_boundary;
    litryn_lineflow_end end;
    litryn_layout_unit natural_advance, max_inline_advance;
    bool overfull;
    size_t first_bidi_run, bidi_run_count, first_visual_cluster, visual_cluster_count;
} litryn_lineflow_line;

typedef struct litryn_lineflow_bidi_run
{
    size_t line, logical_start, logical_length;
    unsigned char level;
    litryn_typesetting_direction direction;
    size_t first_visual_cluster, visual_cluster_count;
} litryn_lineflow_bidi_run;

typedef struct litryn_lineflow_visual_cluster
{
    size_t typesetting_cluster, typesetting_run;
    unsigned char line_level;
} litryn_lineflow_visual_cluster;

typedef struct litryn_lineflow_work
{
    size_t paragraphs, lines, opportunities, reusable_candidates, deferred_candidates, overfull;
    size_t runs_measured, clusters_measured, glyph_advances, candidate_queries, index_steps;
    size_t bidi_paragraphs, bidi_lines, bidi_runs, visual_clusters, peak_scalar_scratch;
    /* Of the paragraphs whose fixed or desired spacing was indexed, each time it was. */
    size_t spaced_clusters;
} litryn_lineflow_work;

typedef struct litryn_lineflow_result litryn_lineflow_result;

typedef struct litryn_lineflow_report
{
    const litryn_linebreak_result *linebreak; /* Association for a deferred handoff. */
    litryn_lineflow_outcome outcome;
    litryn_lineflow_result *result;
    size_t paragraph, line_start, boundary; /* Semantic failure location; NONE on READY. */
    litryn_lineflow_reshape_reason reason;  /* Only for RESHAPE_REQUIRED. */
    litryn_lineflow_work work;
} litryn_lineflow_report;

typedef struct litryn_lineflow_view
{
    const litryn_linebreak_result *linebreak;
    const litryn_lineflow_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_lineflow_line *lines;
    size_t line_count;
    const litryn_lineflow_bidi_run *bidi_runs;
    size_t bidi_run_count;
    const litryn_lineflow_visual_cluster *visual_clusters;
    size_t visual_cluster_count;
} litryn_lineflow_view;

/* Oracle: the whole greedy flow that composition's safe lines are compared with. No
 * fonts/shaping callback or source access.
 * Result borrows immutable linebreak -> typesetting -> itemization -> typography
 * -> authored through destruction. Caller allocator context lives that long.
 * Source/CST need not survive. Operational failure leaves the entire *out unchanged;
 * semantic refusal publishes no partial result. SheenBidi temporary objects use
 * its unmodified default allocator (outside caller failure injection). */
litryn_result litryn_lineflow_build(litryn_allocator allocator,
                                    const litryn_lineflow_request *request,
                                    litryn_lineflow_report *out);
void litryn_lineflow_destroy(litryn_lineflow_result *result);
litryn_result litryn_lineflow_get(const litryn_lineflow_result *result, litryn_lineflow_view *out);

/* Desired spacing (LANGUAGE §6) of a run, which the flow's widths lack and composition adds: its
 * paragraph's desired word spacing less 100%, in whole percents of each word space's natural
 * advance (zero for none), and its desired letter spacing between two eligible clusters, in layout
 * units, already rounded from the face's own space (zero for none, and for a run that takes no
 * letter spacing: not Latin, not left-to-right, a tab or a drop cap). Every line is set with them,
 * justified or not; each is its own contribution to the line's width. */
typedef struct litryn_desired_spacing
{
    litryn_i32 word;
    litryn_layout_unit letter;
} litryn_desired_spacing;

typedef struct litryn_desired_request
{
    size_t paragraph;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em;
    bool tab, drop_cap;
} litryn_desired_request;

/* Synchronous and deterministic: the same request always answers the same. */
typedef litryn_result (*litryn_desired_fn)(void *, const litryn_desired_request *,
                                           litryn_desired_spacing *);

#endif
