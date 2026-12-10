#ifndef LITRYN_MARGIN_PROTRUSION_H
#define LITRYN_MARGIN_PROTRUSION_H
#include "tracking.h"

/* Private fixed-line optical metadata. These are physical, not logical sides. */
typedef enum litryn_margin_protrusion_side
{
    LITRYN_MARGIN_PROTRUSION_LEFT = 0,
    LITRYN_MARGIN_PROTRUSION_RIGHT
} litryn_margin_protrusion_side;

typedef struct litryn_margin_protrusion_geometry
{
    litryn_margin_protrusion_side side;
    size_t logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_u32 origin_mask; /* Uses LITRYN_FONT_EXPANSION_{ORIGINAL,REPLACEMENT,INSERTION}. */
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction, final_direction;
    unsigned char final_level;
    litryn_u32 units_per_em;
    int64_t design_advance;
    litryn_layout_unit natural_advance, expanded_advance;
    litryn_u64 scale_numerator, scale_denominator;
} litryn_margin_protrusion_geometry;

typedef struct litryn_margin_protrusion_policy_request
{
    size_t paragraph;
    const litryn_linebreak_result *linebreak;
    const unsigned char *display_utf8;
    size_t display_length;
    litryn_margin_protrusion_geometry geometry;
} litryn_margin_protrusion_policy_request;

typedef struct litryn_margin_protrusion_limit
{
    bool enabled;
    litryn_layout_unit amount;
} litryn_margin_protrusion_limit;

/* Synchronous deterministic policy; bytes are borrowed only during the call.
 * No publication ordinals, backend tokens, mutation or reentrancy. Disabled means
 * zero amount; enabled amount is in [0, expanded_advance]. The two edge amounts
 * together must not exceed the line's logical final advance. No default amounts. */
typedef litryn_result (*litryn_margin_protrusion_policy_fn)(
    void *, const litryn_margin_protrusion_policy_request *, litryn_margin_protrusion_limit *);

typedef struct litryn_margin_protrusion_result litryn_margin_protrusion_result;

typedef struct litryn_margin_protrusion_request
{
    const litryn_tracking_result *tracking;
    litryn_margin_protrusion_policy_fn
        policy; /* NULL still discovers edges, with zero allowance. */
    void *policy_user;
    /* Optional: the result built on the composition this one's patched (litryn_line_compose_patch,
     * by stamp). Each line the patch kept, at the same final advance, takes its records from
     * there, moved by the patch's differences; only its own records are read, so its borrowed
     * chain may be gone. Any other previous is ignored. */
    const litryn_margin_protrusion_result *previous;
} litryn_margin_protrusion_request;

typedef struct litryn_margin_protrusion_opportunity
{
    size_t line, cluster, display_start, display_length;
    litryn_margin_protrusion_geometry geometry;
    bool enabled;
    litryn_layout_unit amount;
} litryn_margin_protrusion_opportunity;

typedef struct litryn_margin_protrusion_adjustment
{
    size_t line, opportunity, cluster;
    litryn_margin_protrusion_side side;
    litryn_layout_unit amount;
} litryn_margin_protrusion_adjustment;

typedef struct litryn_margin_protrusion_line
{
    size_t input_line;
    litryn_layout_unit logical_final_advance, left_protrusion, right_protrusion, optical_advance;
    bool has_left, has_right;
    size_t left_cluster, right_cluster; /* SIZE_MAX when absent. */
    size_t first_opportunity, opportunity_count, first_adjustment, adjustment_count;
} litryn_margin_protrusion_line;

typedef struct litryn_margin_protrusion_work
{
    size_t lines, nonempty_lines, visual_clusters_examined, suppression_adjustments_examined;
    size_t edge_opportunities, policy_calls, enabled_edges, adjustments;
    size_t glyphs_inspected, mappings_inspected, suppressed_clusters_skipped, left_edges,
        right_edges;
    size_t expansion_adjustments_examined;
    size_t carried_lines; /* Taken from `previous`, not examined (nor counted above). */
} litryn_margin_protrusion_work;

typedef enum litryn_margin_protrusion_outcome
{
    LITRYN_MARGIN_PROTRUSION_READY = 0,
    LITRYN_MARGIN_PROTRUSION_INVALID_POLICY
} litryn_margin_protrusion_outcome;

typedef struct litryn_margin_protrusion_report
{
    litryn_margin_protrusion_outcome outcome;
    litryn_margin_protrusion_result *result;
    size_t line, opportunity; /* SIZE_MAX on READY; opportunity SIZE_MAX for combined refusal. */
    litryn_margin_protrusion_work work;
} litryn_margin_protrusion_report;

typedef struct litryn_margin_protrusion_view
{
    const litryn_tracking_result *tracking;
    const litryn_margin_protrusion_line *lines;
    size_t line_count;
    const litryn_margin_protrusion_opportunity *opportunities;
    size_t opportunity_count;
    const litryn_margin_protrusion_adjustment *adjustments;
    size_t adjustment_count;
} litryn_margin_protrusion_view;

/* Owns three dense derived vectors; borrows tracking and its immutable lower chain
 * through destruction. Operational errors preserve *out; semantic refusal publishes
 * NULL. Every nonempty physical line, including forced/final/display-only, is eligible.
 * Logical advance and glyph geometry never change. Optical advance is a fitting
 * descriptor, never the advance for subsequent inline/block geometry. No positioning. */
litryn_result litryn_margin_protrusion_build(litryn_allocator,
                                             const litryn_margin_protrusion_request *,
                                             litryn_margin_protrusion_report *);
void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *);
litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *,
                                           litryn_margin_protrusion_view *);
/* Whether two results hold the same lines, opportunities and adjustments: the oracle for one
 * that carried lines. */
bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *,
                                    const litryn_margin_protrusion_result *);
#endif
