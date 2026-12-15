#ifndef LITRYN_LINE_DISCRETIONARY_H
#define LITRYN_LINE_DISCRETIONARY_H
#include "lineflow.h"

typedef enum litryn_line_discretionary_outcome
{
    LITRYN_LINE_DISCRETIONARY_READY = 0,
    LITRYN_LINE_DISCRETIONARY_SPLICE_UNSUPPORTED,
    LITRYN_LINE_DISCRETIONARY_INVALID_BOUNDARY,
    LITRYN_LINE_DISCRETIONARY_POLICY_UNAVAILABLE,
    LITRYN_LINE_DISCRETIONARY_INVALID_TRANSFORM,
    LITRYN_LINE_DISCRETIONARY_UNSUPPORTED_TRANSFORM_RANGE,
    LITRYN_LINE_DISCRETIONARY_FONT_UNAVAILABLE,
    LITRYN_LINE_DISCRETIONARY_FONT_IDENTITY_CHANGED,
    LITRYN_LINE_DISCRETIONARY_SHAPER_REJECTED,
    LITRYN_LINE_DISCRETIONARY_INVALID_SHAPER_OUTPUT
} litryn_line_discretionary_outcome;

typedef enum litryn_line_discretionary_side
{
    LITRYN_LINE_DISCRETIONARY_LEFT = 0,
    LITRYN_LINE_DISCRETIONARY_RIGHT
} litryn_line_discretionary_side;

typedef enum litryn_line_discretionary_origin
{
    LITRYN_LINE_DISCRETIONARY_ORIGINAL = 0,
    LITRYN_LINE_DISCRETIONARY_REPLACEMENT,
    LITRYN_LINE_DISCRETIONARY_INSERTION
} litryn_line_discretionary_origin;

typedef struct litryn_line_discretionary_replacement
{
    size_t logical_start, logical_length;
    const unsigned char *utf8;
    size_t length;
} litryn_line_discretionary_replacement;

typedef struct litryn_line_discretionary_transform
{
    litryn_line_discretionary_replacement left, right;
} litryn_line_discretionary_transform;

typedef enum litryn_line_discretionary_trigger
{
    LITRYN_LINE_DISCRETIONARY_SOFT_HYPHEN = 0,
    LITRYN_LINE_DISCRETIONARY_AUTOMATIC_HYPHENATION
} litryn_line_discretionary_trigger;

/* A transform is decided by its boundary, trigger and the runs either side, never by how far the
 * word around an automatic break runs: a search resumed after an edit keeps the lines that end
 * in a word being typed (PARAGRAPH_OPTIMIZATION "Resumed search"). */
typedef struct litryn_line_discretionary_policy_request
{
    size_t paragraph, line_start, boundary, trigger_start, trigger_length;
    litryn_line_discretionary_trigger trigger;
    size_t left_transform_floor;         /* Earliest admissible consumed logical byte. */
    const litryn_typesetting_view *text; /* Borrowed logical scalar/EGC/run facts. */
    const unsigned char *logical_utf8;
    size_t logical_length;
    const litryn_typesetting_run *left_run, *right_run; /* Right may be NULL at context end. */
    const char *left_language, *right_language;         /* Lengths in corresponding key. */
} litryn_line_discretionary_policy_request;

/* One synchronous call. Returned bytes remain valid until this operation returns;
 * they are copied before any font/shaper callbacks. No pointer survives. */
typedef litryn_result (*litryn_line_discretionary_policy_fn)(
    void *user, const litryn_line_discretionary_policy_request *request,
    litryn_line_discretionary_transform *transform, bool *available);

/* Working storage a caller keeps for repeated builds (a search's, a composition's): each build
 * takes it, grows it as it needs and gives it back, so a build after the first allocates its
 * result alone. One build at a time; its vectors hold nothing between builds. */
typedef struct litryn_line_discretionary_scratch
{
    litryn_vector display, mappings, runs, glyphs, clusters;    /* The result, staged. */
    litryn_vector generated, bytes, scalars, egcs, wire, notes; /* A side's probe. */
} litryn_line_discretionary_scratch;

litryn_result litryn_line_discretionary_scratch_init(litryn_line_discretionary_scratch *,
                                                     litryn_allocator);
void litryn_line_discretionary_scratch_destroy(litryn_line_discretionary_scratch *);

typedef struct litryn_line_discretionary_request
{
    const litryn_linebreak_result *linebreak;
    litryn_lineflow_report handoff;
    /* Optional established prefix splice; bounds expansion without changing BOT.
     * A deferred previous line start is admitted only with this composition bound. */
    bool has_left_splice_floor;
    size_t left_splice_floor;
    litryn_line_discretionary_policy_fn policy;
    void *policy_user;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_discretionary_scratch *scratch; /* Optional: NULL builds in storage of its own. */
} litryn_line_discretionary_request;

typedef struct litryn_line_discretionary_mapping
{
    size_t patch, display_start, display_length;
    litryn_line_discretionary_origin origin;
    size_t logical_start, logical_length;
} litryn_line_discretionary_mapping;

typedef struct litryn_line_discretionary_run
{
    size_t patch, display_start, display_length;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_script script;
    litryn_u32 units_per_em, capabilities;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
} litryn_line_discretionary_run;

typedef struct litryn_line_discretionary_cluster
{
    size_t run, display_start, display_length, first_glyph, glyph_count;
    litryn_u32 flags;
    size_t first_mapping, mapping_count;
} litryn_line_discretionary_cluster;

typedef struct litryn_line_discretionary_patch
{
    litryn_line_discretionary_side side;
    size_t original_run, logical_start, logical_length, display_start, display_length;
    size_t first_run, run_count, first_cluster, cluster_count, first_mapping, mapping_count;
    litryn_layout_unit natural_advance;
    bool prefix_splice_safe, suffix_splice_safe;
} litryn_line_discretionary_patch;

typedef struct litryn_line_discretionary_work
{
    size_t boundaries, policy_calls, original_bytes, generated_bytes, scalars, egcs;
    size_t resolver_calls, shaper_calls, runs, clusters_walked, retries;
    size_t glyphs, clusters, mappings, peak_display_bytes;
} litryn_line_discretionary_work;

typedef struct litryn_line_discretionary_result litryn_line_discretionary_result;

typedef struct litryn_line_discretionary_report
{
    litryn_line_discretionary_outcome outcome;
    litryn_line_discretionary_result *result;
    size_t paragraph, line_start, boundary;
    litryn_line_discretionary_work work;
} litryn_line_discretionary_report;

typedef struct litryn_line_discretionary_view
{
    const litryn_linebreak_result *linebreak;
    size_t paragraph, line_start, boundary;
    const unsigned char *display_utf8;
    size_t display_length;
    const litryn_line_discretionary_patch *patches;
    size_t patch_count;
    const litryn_line_discretionary_mapping *mappings;
    size_t mapping_count;
    const litryn_line_discretionary_run *runs;
    size_t run_count;
    const litryn_typesetting_glyph *glyphs; /* cluster indexes this display cluster table. */
    size_t glyph_count;
    const litryn_line_discretionary_cluster *clusters;
    size_t cluster_count;
} litryn_line_discretionary_view;

/* Immutable owned display data, one allocation; borrows linebreak -> typesetting -> itemization
 * -> typography -> authored until destruction. No source/CST or callback storage
 * survives. Operational failure preserves *out; semantic refusal publishes NULL.
 * Callback immutability/reentrancy/token rules match generic typesetting. */
litryn_result litryn_line_discretionary_build(litryn_allocator allocator,
                                              const litryn_line_discretionary_request *request,
                                              litryn_line_discretionary_report *out);
void litryn_line_discretionary_destroy(litryn_line_discretionary_result *result);
litryn_result litryn_line_discretionary_get(const litryn_line_discretionary_result *result,
                                            litryn_line_discretionary_view *out);
#endif
