#ifndef LITRYN_FONT_EXPANSION_H
#define LITRYN_FONT_EXPANSION_H
#include "justification.h"

/* Private derived geometry; ppm limits have no engine default. */
#define LITRYN_FONT_EXPANSION_ORIGINAL UINT32_C(1)
#define LITRYN_FONT_EXPANSION_REPLACEMENT UINT32_C(2)
#define LITRYN_FONT_EXPANSION_INSERTION UINT32_C(4)

typedef struct litryn_font_expansion_policy_request
{
    size_t paragraph;
    const litryn_typesetting_result *typesetting;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em, origin_mask;
    int64_t design_advance;
    litryn_layout_unit base_advance;
} litryn_font_expansion_policy_request;

typedef struct litryn_font_expansion_limit
{
    bool adjustable;
    litryn_u32 stretch_ppm, shrink_ppm;
} litryn_font_expansion_limit;

/* Synchronous deterministic intrinsic geometry policy. No mutation/reentrancy.
 * No callback pointers/tokens survive build. Nonadjustable requires zero ppm;
 * shrink_ppm < 1000000. Zero-width slices are inspected, but have zero capacity.
 * Only effective slices on nonempty SOFT_WRAP lines are inspected, including
 * zero-residual lines. Publication indexes are never policy authority. */
typedef litryn_result (*litryn_font_expansion_policy_fn)(
    void *, const litryn_font_expansion_policy_request *, litryn_font_expansion_limit *);

/* The lines that the request's justification took from `previous`'s scale as they did there, their
 * records taken by reference and moved with them: every line's input is the same. The policy must
 * be the earlier build's (the caller's promise, as for the justification). */
typedef struct litryn_font_expansion_reuse
{
    const struct litryn_font_expansion_result *previous; /* Built with `keep`. */
    /* Those the justification was built with from the one `previous` borrows. */
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_font_expansion_reuse;

typedef struct litryn_font_expansion_request
{
    const litryn_justification_result *justification;
    litryn_font_expansion_policy_fn policy; /* NULL: no slice scales and none is listed. */
    void *policy_user;
    const litryn_font_expansion_reuse *reuse; /* Optional; not with a selection mask. */
    bool keep; /* Later results may take lines from this one. Taking some implies it. */
} litryn_font_expansion_request;

typedef struct litryn_font_expansion_opportunity
{
    size_t line, measurement_fragment, first_cluster, cluster_count;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction;
    litryn_u32 units_per_em, origin_mask;
    int64_t design_advance;
    litryn_layout_unit base_advance;
    bool adjustable;
    litryn_u32 stretch_ppm, shrink_ppm;
    litryn_layout_unit stretch, shrink;
} litryn_font_expansion_opportunity;

typedef struct litryn_font_expansion_adjustment
{
    size_t line, opportunity, measurement_fragment, first_cluster, cluster_count;
    litryn_layout_unit base_advance, advance_delta;
    litryn_u64 scale_numerator, scale_denominator; /* Reduced, positive, exact. */
} litryn_font_expansion_adjustment;

typedef struct litryn_font_expansion_line
{
    size_t input_line, first_opportunity, opportunity_count, first_adjustment, adjustment_count;
    litryn_layout_unit justified_advance, requested_residual, total_stretch, total_shrink;
    litryn_layout_unit applied_expansion, final_advance, residual;
    bool expanded, underfull, overfull;
} litryn_font_expansion_line;

typedef struct litryn_font_expansion_work
{
    size_t kept_ranges, kept_lines; /* Taken by reference, in so many ranges; not in `lines`. */
    size_t lines, eligible_lines, fragments, opportunities, policy_calls;
    size_t adjustable_opportunities, stretch_lines, shrink_lines, adjustments, expanded_clusters;
    size_t glyphs_inspected, mappings_inspected, suppressed_clusters_excluded, peak_opportunities;
} litryn_font_expansion_work;

typedef enum litryn_font_expansion_outcome
{
    LITRYN_FONT_EXPANSION_READY = 0,
    LITRYN_FONT_EXPANSION_INVALID_POLICY
} litryn_font_expansion_outcome;
typedef struct litryn_font_expansion_result litryn_font_expansion_result;

typedef struct litryn_font_expansion_report
{
    litryn_font_expansion_outcome outcome;
    litryn_font_expansion_result *result;
    size_t line, opportunity, measurement_fragment; /* SIZE_MAX on READY. */
    litryn_font_expansion_work work;
} litryn_font_expansion_report;

typedef struct litryn_font_expansion_view
{
    const litryn_justification_result *justification;
    size_t line_count, opportunity_count, adjustment_count;
    size_t overfull_lines;
    const litryn_line_directory *directory;
    /* Contiguous arrays for a fresh build without keep or reuse. Otherwise NULL. */
    const litryn_font_expansion_line *lines;
    const litryn_font_expansion_opportunity *opportunities;
    const litryn_font_expansion_adjustment *adjustments;
} litryn_font_expansion_view;

/* All three streams share the row last read. Zero-initialize and set view. */
typedef struct litryn_font_expansion_reader
{
    const litryn_font_expansion_view *view;
    litryn_line_record_reader records;
} litryn_font_expansion_reader;

static inline litryn_font_expansion_line
litryn_font_expansion_line_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_line *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_LINES, i);
    litryn_font_expansion_line l = *stored;
    l.input_line += r->records.line;
    l.first_opportunity += r->records.opportunity;
    l.first_adjustment += r->records.adjustment;
    return l;
}

static inline litryn_font_expansion_opportunity
litryn_font_expansion_opportunity_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_opportunity *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_OPPORTUNITIES, i);
    litryn_font_expansion_opportunity o = *stored;
    o.line += r->records.line;
    o.first_cluster += r->records.cluster;
    o.measurement_fragment += r->records.fragment;
    return o;
}

static inline litryn_font_expansion_adjustment
litryn_font_expansion_adjustment_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_adjustment *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_ADJUSTMENTS, i);
    litryn_font_expansion_adjustment a = *stored;
    a.line += r->records.line;
    a.opportunity += r->records.opportunity;
    a.first_cluster += r->records.cluster;
    a.measurement_fragment += r->records.fragment;
    return a;
}

/* Owns derived arrays only; borrows justification through destruction. Operational
 * errors preserve *out byte-for-byte; semantic invalid policy publishes NULL.
 * Suppressed clusters are excluded. Word-space deltas are never scaled. Final and
 * forced lines have no opportunities, residual=0, and keep their overfull flag.
 * A future renderer scales glyph x geometry about the retained slice's inline
 * start, preserving y, glyph/font identity and provenance. No renderer is called. */
litryn_result litryn_font_expansion_build(litryn_allocator, const litryn_font_expansion_request *,
                                          litryn_font_expansion_report *);
void litryn_font_expansion_destroy(litryn_font_expansion_result *);
litryn_result litryn_font_expansion_get(const litryn_font_expansion_result *,
                                        litryn_font_expansion_view *);
/* NULL preserves the ordinary route; otherwise count equals the current paragraph
 * count. False paragraphs retain identity refinement and execute no policy. */
litryn_result litryn_font_expansion_build_selected(litryn_allocator,
                                                   const litryn_font_expansion_request *,
                                                   const bool *, size_t,
                                                   litryn_font_expansion_report *);
/* The adjustments that scale. */
size_t litryn_font_expansion_expanded_fragments(const litryn_font_expansion_result *);
/* Whether the result's records are allocated by this allocator (and so may outlive what owns
 * another). */
bool litryn_font_expansion_allocated_by(const litryn_font_expansion_result *, litryn_allocator);
/* Whether later results may take lines from it: it was built with keep, or has none. */
bool litryn_font_expansion_keepable(const litryn_font_expansion_result *);
/* A store holds the immutable result beside its input. Drop with litryn_font_expansion_destroy. */
void litryn_font_expansion_retain(litryn_font_expansion_result *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_font_expansion_equal(const litryn_font_expansion_result *,
                                 const litryn_font_expansion_result *);
#endif
