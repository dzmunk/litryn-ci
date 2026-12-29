#ifndef LITRYN_TRACKING_H
#define LITRYN_TRACKING_H
#include "font_expansion.h"

/* Intrinsic immutable cluster facts. Display bytes borrow the lower composition;
 * callback arguments are synchronous. No publication ordinal or backend token. No line's glyph
 * scaling enters them, so a pair's capacity is the same in every line that holds the pair. */
typedef struct litryn_tracking_cluster
{
    const unsigned char *display_utf8;
    size_t display_length, logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_u32 origin_mask;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction, final_direction;
    unsigned char final_level;
    litryn_u32 units_per_em;
    int64_t design_advance;
    litryn_layout_unit natural_advance;
} litryn_tracking_cluster;

typedef struct litryn_tracking_policy_request
{
    size_t paragraph;
    const litryn_typesetting_result *typesetting;
    litryn_tracking_cluster left, right; /* Physical neighbors in final visual order. */
} litryn_tracking_policy_request;

typedef struct litryn_tracking_capacity
{
    bool adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_tracking_capacity;

/* Deterministic, synchronous, no mutation/reentrancy. Capacities must be
 * nonnegative; nonadjustable requires both zero. Shrink may intentionally overlap
 * glyph geometry; no outline-derived or arbitrary local shrink bound is imposed. */
typedef litryn_result (*litryn_tracking_policy_fn)(void *, const litryn_tracking_policy_request *,
                                                   litryn_tracking_capacity *);

typedef struct litryn_tracking_request
{
    const litryn_font_expansion_result *expansion;
    litryn_tracking_policy_fn policy; /* NULL: no pair can move and none is listed. */
    void *policy_user;
} litryn_tracking_request;

typedef struct litryn_tracking_opportunity
{
    size_t line, left_cluster, right_cluster;
    litryn_tracking_cluster left, right;
    bool adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_tracking_opportunity;

typedef struct litryn_tracking_adjustment
{
    size_t line, opportunity, left_cluster, right_cluster;
    litryn_layout_unit advance_delta; /* Additive physical separation, never scaled. */
} litryn_tracking_adjustment;

typedef struct litryn_tracking_line
{
    size_t input_line, first_opportunity, opportunity_count, first_adjustment, adjustment_count;
    litryn_layout_unit expansion_final_advance, requested_residual, total_stretch, total_shrink;
    litryn_layout_unit applied_tracking, final_advance, residual;
    bool tracked, underfull, overfull;
} litryn_tracking_line;

typedef struct litryn_tracking_work
{
    size_t lines, eligible_lines, visual_clusters_examined, suppression_adjustments_examined;
    size_t suppressed_clusters_skipped, opportunities, policy_calls, adjustable_opportunities;
    size_t stretch_lines, shrink_lines, adjustments, tracked_boundaries;
    size_t glyphs_inspected, mappings_inspected, peak_opportunities;
} litryn_tracking_work;

typedef enum litryn_tracking_outcome
{
    LITRYN_TRACKING_READY = 0,
    LITRYN_TRACKING_INVALID_POLICY
} litryn_tracking_outcome;
typedef struct litryn_tracking_result litryn_tracking_result;

typedef struct litryn_tracking_report
{
    litryn_tracking_outcome outcome;
    litryn_tracking_result *result;
    size_t line, opportunity; /* SIZE_MAX on READY. */
    litryn_tracking_work work;
} litryn_tracking_report;

typedef struct litryn_tracking_view
{
    const litryn_font_expansion_result *expansion;
    /* With no policy, the expansion's segments already hold every value. */
    const litryn_font_expansion_view *untracked;
    const litryn_tracking_line *records;
    size_t overfull_lines;
    size_t line_count;
    const litryn_tracking_opportunity *opportunities;
    size_t opportunity_count;
    const litryn_tracking_adjustment *adjustments;
    size_t adjustment_count;
} litryn_tracking_view;

/* A caller already reading the expansion may supply its line to avoid a second
 * lookup. Expansion and tracking use the same target and eligibility for residuals. */
static inline litryn_tracking_line litryn_tracking_read_line(const litryn_tracking_view *v,
                                                             size_t i,
                                                             const litryn_font_expansion_line *e)
{
    if (v->records)
    {
        return v->records[i];
    }
    litryn_font_expansion_line line;
    if (!e)
    {
        litryn_font_expansion_reader reader = {.view = v->untracked};
        line = litryn_font_expansion_line_at(&reader, i);
        e = &line;
    }
    return (litryn_tracking_line){.input_line = e->input_line,
                                  .expansion_final_advance = e->final_advance,
                                  .requested_residual = e->residual,
                                  .final_advance = e->final_advance,
                                  .residual = e->residual,
                                  .underfull = e->underfull,
                                  .overfull = e->overfull};
}

static inline litryn_tracking_line litryn_tracking_line_at(const litryn_tracking_view *v, size_t i)
{
    return litryn_tracking_read_line(v, i, NULL);
}

/* Owns immutable records, borrows expansion/lower chain through destruction.
 * Only nonempty SOFT_WRAP lines have opportunities. Suppressed clusters break
 * adjacency; no line-edge pairs or bridges are fabricated. Final/forced lines
 * retain expansion width, with residual=0. Operational errors preserve *out;
 * semantic invalid capacity publishes NULL. Source/CST is not required.
 * A future geometry consumer accumulates signed deltas in physical visual order,
 * independently of glyph expansion scales and word-space displacement. */
litryn_result litryn_tracking_build(litryn_allocator, const litryn_tracking_request *,
                                    litryn_tracking_report *);
void litryn_tracking_destroy(litryn_tracking_result *);
litryn_result litryn_tracking_get(const litryn_tracking_result *, litryn_tracking_view *);
/* NULL preserves the ordinary route; otherwise count equals the current paragraph
 * count. False paragraphs retain identity refinement and execute no policy. */
litryn_result litryn_tracking_build_selected(litryn_allocator, const litryn_tracking_request *,
                                             const bool *, size_t, litryn_tracking_report *);
#endif
