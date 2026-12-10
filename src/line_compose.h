#ifndef LITRYN_LINE_COMPOSE_H
#define LITRYN_LINE_COMPOSE_H
#include "line_discretionary.h"
#include "line_plan.h"
#include "line_reconstruct.h"

typedef enum litryn_line_compose_outcome
{
    LITRYN_LINE_COMPOSE_READY = 0,
    LITRYN_LINE_COMPOSE_PATCH_SPLICE_UNSUPPORTED,
    LITRYN_LINE_COMPOSE_UNSUPPORTED_VISUAL_CLUSTER_BOUNDARY,
    LITRYN_LINE_COMPOSE_UNSAFE_RECONSTRUCTION_REFUSED,
    LITRYN_LINE_COMPOSE_DISCRETIONARY_REFUSED
} litryn_line_compose_outcome;

typedef enum litryn_line_compose_affinity
{
    LITRYN_LINE_COMPOSE_BEFORE = 0,
    LITRYN_LINE_COMPOSE_AFTER
} litryn_line_compose_affinity;

typedef struct litryn_line_compose_result litryn_line_compose_result;

/* Copying paragraphs from an earlier composition of the same story built from a plan
 * (litryn_line_compose_build_plan): for each input paragraph, the earlier composition's paragraph
 * whose plan is this one's (equal plan identities), or SIZE_MAX to compose it. A copied paragraph's
 * records are that paragraph's, every index rebased and its logical and display offsets shifted;
 * its plan lines must match the earlier lines in count, extent and end, or the build refuses. The
 * earlier composition is read only through its arrays: it may outlive the inputs it borrowed. */
typedef struct litryn_line_compose_reuse
{
    const litryn_line_compose_result *previous;
    const size_t *paragraphs;
    size_t paragraph_count;
    /* Optional: `previous` itself, which nothing else holds (litryn_line_compose_sole) and made
     * with this build's allocator. Its paragraphs copied in order at the front and the back stay
     * in it, the front in place and the back moved and renumbered, the others are composed and
     * spliced between; it is the result, with one more reference. Reading it before the build
     * ends is the caller's to prevent; a refused or failed build may leave it changed, so its
     * holder must not take it as `previous` again unless the build succeeded. */
    litryn_line_compose_result *patch;
} litryn_line_compose_reuse;

typedef struct litryn_line_compose_request
{
    const litryn_linebreak_result *linebreak;
    litryn_layout_unit max_inline_advance;
    litryn_typesetting_resolve_font_fn resolve_font;
    void *font_user;
    litryn_typesetting_shape_fn shape;
    void *shape_user;
    litryn_line_discretionary_policy_fn policy;
    void *policy_user;
    const litryn_line_compose_reuse *reuse; /* Optional; plans only. */
    /* Optional, nonzero: names this result for consumers of the one it patches
     * (litryn_line_compose_patch). Unique in the caller's session. */
    litryn_u64 stamp;
    /* Optional, borrowed for the build: an engine made of `linebreak` at `max_inline_advance`
     * (litryn_flow_serves; the search's evaluator has one), used instead of measuring the story
     * again. Any other is refused. */
    struct litryn_flow_engine *engine;
    /* Optional: each run's desired spacing (LANGUAGE_12 §6, litryn_desired_fn), in every line's
     * width; NULL sets none. */
    litryn_desired_fn desired;
    void *desired_user;
} litryn_line_compose_request;

typedef struct litryn_line_compose_mapping
{
    size_t line, display_start, display_length;
    litryn_line_discretionary_origin origin; /* Shared ORIGINAL/REPLACEMENT/INSERTION values. */
    size_t logical_start, logical_length;
    litryn_line_compose_affinity affinity;
} litryn_line_compose_mapping;

typedef struct litryn_line_compose_run
{
    size_t line, display_start, display_length;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    unsigned char level; /* Final per-line level. */
    litryn_typesetting_direction direction;
    litryn_typesetting_direction shaping_direction; /* Preserved across final L1 subdivision. */
    litryn_typesetting_script script;
    litryn_u32 units_per_em, capabilities;
    size_t first_glyph, glyph_count, first_cluster, cluster_count;
    /* Final bidi may subdivide one selected shaping fragment. Its rounding group
     * stays intact: sum glyph advances across this group's runs, then scale once. */
    size_t measurement_fragment;
    /* A tab (LANGUAGE_12 §4) is a run of its own, one cluster shaped as a space: its advance is
     * the distance to its line's next stop, in layout units, never its glyph's. */
    bool tab;
    litryn_layout_unit tab_advance;
    int64_t tab_space; /* Its space's advance in design units: four make a default stop. */
    litryn_tab_stops tab_stops;
    /* Its stop's leader, when the gap holds a whole repetition: from glyph leader_first of its
     * one cluster (after its space), leader_glyphs glyphs per repetition, repeated, each advancing
     * nothing, its x_offset where it stands in its repetition in design units. The first
     * repetition starts leader_start after the tab and each next one leader_width after it, on a
     * grid of that width from the line's content start, so leaders on successive lines line up.
     * leader_glyphs is zero otherwise. */
    litryn_layout_unit leader_start, leader_width;
    litryn_u32 leader_first, leader_glyphs;
    /* An inline object (LANGUAGE_12 §5) is a run of its own, one cluster holding a space's glyph
     * that advances nothing: its advance is its width, kept at a line's end, and object_ascent
     * its height above the baseline, layout units, exact lengths rounded once. */
    bool object;
    litryn_layout_unit object_advance, object_ascent;
    /* Maths' depth below the baseline (LANGUAGE_12 §12), zero for any other object. */
    litryn_layout_unit object_descent;
    /* A piece of inline maths (litryn_typesetting_run.math_start): where its start stands from its
     * whole formula's origin, layout units, which its glyphs' places are measured from; and
     * whether it is the space between two pieces, discarded at a soft line end. */
    litryn_layout_unit math_origin;
    bool math_gap;
    /* A drop cap's letters (LANGUAGE_12 §4): the lines it drops, zero otherwise. Its fonts never
     * set its line's extent; geometry sets it on the baseline that many lines down. */
    unsigned char drop_cap;
    /* Its desired word and letter spacing (LANGUAGE_12 §6), zero for none. */
    litryn_desired_spacing desired;
} litryn_line_compose_run;

/* A story's composed runs, glyphs, mappings and bidi runs are counted in 32 bits: a
 * representation width (4,294,967,295 records, several terabytes of composition), not a budget;
 * composition refuses with LITRYN_ERROR_LIMIT beyond it. Byte offsets stay full width. */
#define LITRYN_LINE_COMPOSE_NONE UINT32_MAX /* bidi_run before final bidi assigns one. */

typedef struct litryn_line_compose_cluster
{
    size_t display_start, logical_start;
    litryn_u32 run, display_length, first_glyph, glyph_count;
    litryn_u32 first_mapping, mapping_count, logical_length, bidi_run;
    litryn_u32 flags;
    litryn_line_compose_affinity affinity; /* Meaningful for insertion-only association. */
} litryn_line_compose_cluster;

typedef struct litryn_line_compose_line
{
    size_t paragraph, logical_start, logical_length, consumed_boundary;
    litryn_lineflow_end end;
    size_t display_start, display_length;
    /* natural_advance includes desired_advance, the desired word and letter spacing (LANGUAGE_12
     * §6) of its clusters (litryn_desired_line). */
    litryn_layout_unit natural_advance, max_inline_advance, desired_advance;
    bool overfull;
    size_t first_run, run_count, first_mapping, mapping_count;
    size_t first_bidi_run, bidi_run_count, first_visual_cluster, visual_cluster_count;
} litryn_line_compose_line;

typedef struct litryn_line_compose_bidi_run
{
    size_t line, logical_start, logical_length;
    unsigned char level;
    litryn_typesetting_direction direction;
    litryn_typesetting_direction shaping_direction; /* Preserved across final L1 subdivision. */
    bool synthetic; /* No logical UAX #9 line exists for a display-only line. */
    size_t first_visual_cluster, visual_cluster_count;
} litryn_line_compose_bidi_run;

typedef struct litryn_line_compose_visual_cluster
{
    litryn_u32 cluster; /* 32-bit record width, see LITRYN_LINE_COMPOSE_NONE. */
} litryn_line_compose_visual_cluster;

typedef struct litryn_line_compose_work
{
    litryn_lineflow_work flow;
    size_t paragraphs, lines, safe_selections, deferred_handoffs;
    size_t reconstructions, discretionaries, patch_retries, prefix_lines, overfull;
    size_t runs, glyphs, clusters, mappings, display_bytes, visual_clusters;
    size_t peak_active_bytes, peak_active_clusters;
    size_t copied_paragraphs; /* Taken from litryn_line_compose_request.reuse. */
} litryn_line_compose_work;

typedef struct litryn_line_compose_report
{
    litryn_line_compose_outcome outcome;
    litryn_line_compose_result *result;
    size_t paragraph, line_start, boundary;
    litryn_lineflow_reshape_reason reason;
    litryn_line_reconstruct_outcome reconstruction;
    litryn_line_discretionary_outcome discretionary;
    litryn_line_compose_work work;
} litryn_line_compose_report;

typedef struct litryn_line_compose_view
{
    const litryn_linebreak_result *linebreak;
    const unsigned char *display_utf8;
    size_t display_length;
    const litryn_lineflow_paragraph *paragraphs;
    size_t paragraph_count;
    const litryn_line_compose_line *lines;
    size_t line_count;
    const litryn_line_compose_mapping *mappings;
    size_t mapping_count;
    const litryn_line_compose_run *runs;
    size_t run_count;
    const litryn_typesetting_glyph *glyphs; /* cluster indexes composed clusters. */
    size_t glyph_count;
    const litryn_line_compose_cluster *clusters;
    size_t cluster_count;
    const litryn_line_compose_bidi_run *bidi_runs;
    size_t bidi_run_count;
    const litryn_line_compose_visual_cluster *visual_clusters;
    size_t visual_cluster_count;
} litryn_line_compose_view;

/* Complete owned display artifact, borrowing only linebreak -> typesetting ->
 * itemization -> typography -> authored. No intermediate patch lifetime escapes.
 * Callbacks may be NULL for safe-only input; deferred input reports refusal when
 * its callback is absent. Existing callback immutability/token rules apply.
 * Operational failure preserves *out; semantic failure publishes NULL. */
litryn_result litryn_line_compose_build(litryn_allocator allocator,
                                        const litryn_line_compose_request *request,
                                        litryn_line_compose_report *out);
/* Replay an explicit complete plan. Automatic entries must have been authorized
 * against the same immutable hyphenation chain by the optimizer; this lower layer
 * validates topology and transforms, not external candidate provenance. */
litryn_result litryn_line_compose_build_plan(litryn_allocator allocator,
                                             const litryn_line_compose_request *request,
                                             const litryn_line_plan *plan,
                                             litryn_line_compose_report *out);

/* What a build kept of the result it patched (litryn_line_compose_reuse.patch), so that what was
 * made from that result can be carried over without checking each record again (LIVE_PUBLISHING,
 * identity across stages). Differences are modular: a moved index is the old one plus it. */
typedef struct litryn_line_compose_patch
{
    litryn_u64 stamp; /* The request's. */
    /* The patched result's stamp before this build; zero when this build patched nothing or
     * either stamp is absent. Only then are the fields below set. */
    litryn_u64 from;
    /* Lines [0, front_lines) are the patched result's in place; their logical offsets too when
     * front_logical (else some moved). */
    size_t front_lines;
    bool front_logical;
    /* The patched result's lines from tail_from are this one's from tail_to, each index moved by
     * the differences (lines, clusters, glyphs, mappings, display bytes); their logical offsets by
     * `logical` when tail_logical (else not all by the same). */
    size_t tail_from, tail_to;
    size_t lines, clusters, glyphs, mappings, bytes, logical;
    bool tail_logical;
} litryn_line_compose_patch;

litryn_result litryn_line_compose_patch_get(const litryn_line_compose_result *,
                                            litryn_line_compose_patch *);
/* A result is reference counted: retain adds a holder, destroy removes one and frees the last. */
void litryn_line_compose_retain(litryn_line_compose_result *result);
/* Its only holder is the caller's reference. */
bool litryn_line_compose_sole(const litryn_line_compose_result *result);
bool litryn_line_compose_same_allocator(const litryn_line_compose_result *result,
                                        litryn_allocator allocator);
void litryn_line_compose_destroy(litryn_line_compose_result *result);
litryn_result litryn_line_compose_get(const litryn_line_compose_result *result,
                                      litryn_line_compose_view *out);
/* Complete selected paragraphs in ascending order; missing paragraphs use the
 * ordinary greedy composer. Each supplied paragraph must be complete. */
litryn_result litryn_line_compose_build_mixed(litryn_allocator, const litryn_line_compose_request *,
                                              const litryn_line_plan *,
                                              litryn_line_compose_report *);

/* Fixed letter spacing (LANGUAGE_12 §6, `tracking`), its own contribution to every width, never
 * scaled by glyph scaling or justification. A run's amount is its key's em coefficient of its
 * materialized size, rounded once (zero for none). It follows each tracked cluster: a cluster with
 * a glyph advance, other than a word space (U+0020), a tab or a drop cap's letter, and other than
 * its line's last tracked cluster in logical order, so neither of a line's edges takes any
 * (litryn_fixed_tracking_amount is in shaped_fragment.h). */
/* Whether a run asks for fixed letter spacing. */
bool litryn_fixed_tracking_asked(const litryn_line_compose_run *run);
/* A line's runs first_run to first_run + run_count of view v: their fixed letter spacing, and the
 * line's last tracked cluster (SIZE_MAX for none), which takes none. A line whose runs ask for
 * none sums nothing and leaves *last SIZE_MAX. */
litryn_result litryn_fixed_tracking_line(const litryn_line_compose_view *v, size_t first_run,
                                         size_t run_count, litryn_layout_unit *total, size_t *last);
/* One cluster's fixed letter spacing, given its line's last tracked cluster. */
litryn_result litryn_fixed_tracking_cluster(const litryn_line_compose_view *v, size_t cluster,
                                            size_t last, litryn_layout_unit *out);

/* Desired spacing (LANGUAGE_12 §6), its own contribution to every width of every line, justified
 * or not. A word space (a cluster displaying one U+0020, not a tab) other than one suppressed at
 * its line's end takes its run's desired word spacing (litryn_desired_space_amount). A cluster and
 * the next one of its line, in logical order, both eligible (litryn_desired_letter_eligible) and of
 * one class (litryn_desired_pair), take their runs' desired letter spacing once, after the first.
 * One cluster's two amounts, given the end of its line's clusters and whether it is suppressed. */
litryn_result litryn_desired_cluster(const litryn_line_compose_view *v, size_t cluster,
                                     size_t line_end, bool suppressed, litryn_layout_unit *word,
                                     litryn_layout_unit *letter);
/* Clusters [first, end) of a line: the sum of their amounts, those from `suppressed` on (the
 * line's suppressed suffix; `end` for none) taking no word spacing. */
litryn_result litryn_desired_line(const litryn_line_compose_view *v, size_t first, size_t end,
                                  size_t suppressed, litryn_layout_unit *out);
#endif
