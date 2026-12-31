#ifndef LITRYN_LINE_RECONSTRUCT_H
#define LITRYN_LINE_RECONSTRUCT_H
#include "lineflow.h"

typedef enum litryn_line_reconstruct_outcome
{
    LITRYN_LINE_RECONSTRUCT_READY = 0,
    LITRYN_LINE_RECONSTRUCT_SPLICE_UNSUPPORTED,
    LITRYN_LINE_RECONSTRUCT_INVALID_BOUNDARY,
    LITRYN_LINE_RECONSTRUCT_DISCRETIONARY_TEXT_REQUIRED,
    LITRYN_LINE_RECONSTRUCT_FONT_UNAVAILABLE,
    LITRYN_LINE_RECONSTRUCT_FONT_IDENTITY_CHANGED,
    LITRYN_LINE_RECONSTRUCT_SHAPER_REJECTED,
    LITRYN_LINE_RECONSTRUCT_INVALID_SHAPER_OUTPUT
} litryn_line_reconstruct_outcome;

typedef enum litryn_line_reconstruct_side
{
    LITRYN_LINE_RECONSTRUCT_LEFT = 0,
    LITRYN_LINE_RECONSTRUCT_RIGHT
} litryn_line_reconstruct_side;

typedef struct litryn_line_reconstruct_request
{
    const litryn_typesetting_result *typesetting;
    litryn_lineflow_report handoff; /* Value copy of the associated deferred report. */
    /* Optional established prefix splice; bounds expansion without changing BOT.
     * A deferred previous line start is admitted only with this composition bound. */
    bool has_left_splice_floor;
    size_t left_splice_floor;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
} litryn_line_reconstruct_request;

typedef struct litryn_line_reconstruct_patch
{
    size_t original_run, logical_start, logical_length;
    litryn_line_reconstruct_side side;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
    litryn_u32 units_per_em, capabilities;
    litryn_layout_unit natural_advance;
    bool prefix_splice_safe, suffix_splice_safe;
} litryn_line_reconstruct_patch;

typedef struct litryn_line_reconstruct_work
{
    size_t boundaries, sides, original_runs, egcs, resolver_calls, shaper_calls;
    size_t clusters_walked, retries, glyphs, clusters, peak_wire_glyphs;
} litryn_line_reconstruct_work;

typedef struct litryn_line_reconstruct_result litryn_line_reconstruct_result;

typedef struct litryn_line_reconstruct_report
{
    litryn_line_reconstruct_outcome outcome;
    litryn_line_reconstruct_result *result;
    size_t paragraph, line_start, boundary, logical_start, logical_length;
    litryn_line_reconstruct_work work;
} litryn_line_reconstruct_report;

typedef struct litryn_line_reconstruct_view
{
    const litryn_typesetting_result *typesetting;
    size_t paragraph, line_start, boundary;
    const litryn_line_reconstruct_patch *patches;
    size_t patch_count;
    const litryn_typesetting_glyph *glyphs;
    size_t glyph_count;
    /* cluster.run indexes patches here; patch.original_run reaches old shaping. */
    const litryn_typesetting_cluster *clusters;
    size_t cluster_count;
} litryn_line_reconstruct_view;

/* Reconstruct one validated unsafe handoff, without selecting/resuming lines.
 * Result borrows linebreak -> typesetting -> itemization -> typography -> authored.
 * Source/CST need not survive. Caller allocator/context and borrowed owners stay
 * alive through destruction. Font tokens live only through their immediate shape
 * attempt; retries reacquire EGCs in logical order. Callbacks obey typesetting's
 * immutability/nonreentrancy contract. Operational errors leave *out untouched;
 * semantic refusals publish no partial result. No source/display text is inserted. */
litryn_result litryn_line_reconstruct_build(litryn_allocator allocator,
                                            const litryn_line_reconstruct_request *request,
                                            litryn_line_reconstruct_report *out);
/* Read-only request equivalence proof. The actual start/floor must be strictly
 * before retained LEFT; validation is repeated, with no provider calls. */
litryn_result litryn_line_reconstruct_can_reuse(const litryn_line_reconstruct_result *,
                                                const litryn_line_reconstruct_request *, bool *);
void litryn_line_reconstruct_destroy(litryn_line_reconstruct_result *result);
litryn_result litryn_line_reconstruct_get(const litryn_line_reconstruct_result *result,
                                          litryn_line_reconstruct_view *out);
#endif
