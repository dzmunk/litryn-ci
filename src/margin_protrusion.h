#ifndef LITRYN_MARGIN_PROTRUSION_H
#define LITRYN_MARGIN_PROTRUSION_H
#include "tracking.h"

/* Private fixed-line optical metadata. These are physical, not logical sides. */
typedef enum litryn_margin_protrusion_side
{
    LITRYN_MARGIN_PROTRUSION_LEFT = 0,
    LITRYN_MARGIN_PROTRUSION_RIGHT
} litryn_margin_protrusion_side;

/* Which amounts set an edge's hang (TEXT_COMPOSITION "Optical margin alignment"). */
typedef enum litryn_margin_protrusion_source
{
    LITRYN_MARGIN_PROTRUSION_NO_SOURCE = 0, /* No amount: the edge hangs nothing. */
    LITRYN_MARGIN_PROTRUSION_DEFAULT,       /* microtype's default amounts. */
    LITRYN_MARGIN_PROTRUSION_FONT,          /* The face's own `lfbd` or `rtbd`. */
    LITRYN_MARGIN_PROTRUSION_AMOUNTS        /* The paragraph's `protrusion-amounts` table. */
} litryn_margin_protrusion_source;

typedef struct litryn_margin_protrusion_geometry
{
    litryn_margin_protrusion_side side;
    /* The cluster's first and last glyphs in visual order; UINT32_MAX for none. */
    litryn_u32 left_glyph, right_glyph;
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
    size_t line_in_paragraph; /* The edge's line's number in its paragraph, its first 0. */
    /* The cluster is its line's only one at both edges: its two amounts together are at most its
     * advance, the right one taking what the left one leaves. */
    bool alone;
    const litryn_typesetting_result *typesetting;
    const unsigned char *display_utf8;
    size_t display_length;
    litryn_margin_protrusion_geometry geometry;
} litryn_margin_protrusion_policy_request;

typedef struct litryn_margin_protrusion_limit
{
    bool enabled;
    litryn_layout_unit amount;
    litryn_margin_protrusion_source source;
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
    bool keep; /* A later result will take lines of this one: they are stored by line, not flat. */
    /* Optional: a result built with keep on the composition this one's patched, or on one whose
     * lines that one's equal (litryn_line_compose_patch, by origin). Each line the patch kept, at
     * the same final advance and aligned edge count, takes its record from there by reference; only
     * its records are read, so its borrowed chain may be gone. Any other previous is ignored. */
    const litryn_margin_protrusion_result *previous;
    /* Both layouts use the selected plans of one store. For its direct
     * predecessor the composition patch then proves the same final
     * advances, base direction and alignment on every retained line. */
    bool selected_plans;
} litryn_margin_protrusion_request;

/* A line's edges, the outermost clusters it shows, with the policy's answer for each. */
typedef struct litryn_margin_protrusion_line
{
    size_t input_line;
    litryn_layout_unit logical_final_advance, left_protrusion, right_protrusion, optical_advance;
    size_t left_cluster, right_cluster; /* SIZE_MAX, both, in a line that shows none. */
    litryn_margin_protrusion_source left_source, right_source;
    bool left_enabled, right_enabled;
    unsigned char aligned; /* Nonzero hangs on the start edge or both justified edges. */
} litryn_margin_protrusion_line;

typedef struct litryn_margin_protrusion_work
{
    size_t lines, nonempty_lines, visual_clusters_examined, suppression_adjustments_examined;
    size_t policy_calls, enabled_edges;
    size_t glyphs_inspected, mappings_inspected, suppressed_clusters_skipped;
    size_t expansion_adjustments_examined;
    /* Lines taken by reference: those certified by matching plans, and by comparing their final
     * advance and aligned edges, `advance_checks` lines compared. */
    size_t carried_lines, certified_lines, advance_checks;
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
    size_t line; /* SIZE_MAX on READY. */
    litryn_margin_protrusion_work work;
} litryn_margin_protrusion_report;

typedef struct litryn_margin_protrusion_view
{
    const litryn_tracking_result *tracking;
    size_t line_count, aligned_count; /* The latter its lines' `aligned` together. */
    const litryn_line_directory *directory;
    const litryn_margin_protrusion_line *lines; /* NULL when the result was built with keep. */
} litryn_margin_protrusion_view;

/* Zero-initialize and set view. */
typedef struct litryn_margin_protrusion_reader
{
    const litryn_margin_protrusion_view *view;
    litryn_line_record_reader records;
} litryn_margin_protrusion_reader;

static inline litryn_margin_protrusion_line
litryn_margin_protrusion_line_at(litryn_margin_protrusion_reader *r, size_t i)
{
    const litryn_margin_protrusion_line *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_LINES, i);
    litryn_margin_protrusion_line l = *stored;
    l.input_line += r->records.line;
    if (l.left_cluster != SIZE_MAX)
    {
        l.left_cluster += r->records.cluster;
        l.right_cluster += r->records.cluster;
    }
    return l;
}

/* Owns its lines' records, those it takes with the results that share them; borrows tracking and
 * its immutable lower chain through destruction. Operational errors preserve *out; semantic refusal
 * publishes NULL. Every nonempty physical line, including forced/final/display-only, is eligible.
 * Logical advance and glyph geometry never change. Optical advance is a fitting descriptor, never
 * the advance for subsequent inline/block geometry. No positioning. */
litryn_result litryn_margin_protrusion_build(litryn_allocator,
                                             const litryn_margin_protrusion_request *,
                                             litryn_margin_protrusion_report *);
void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *);
litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *,
                                           litryn_margin_protrusion_view *);
/* Whether two results built on the same tracking hold the same lines: the oracle for one that took
 * lines from the result before it. */
bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *,
                                    const litryn_margin_protrusion_result *);
#endif
