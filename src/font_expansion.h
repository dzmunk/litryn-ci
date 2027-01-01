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

typedef struct litryn_font_expansion_request
{
    const litryn_justification_result *justification;
    litryn_font_expansion_policy_fn policy; /* NULL: no slice scales and none is listed. */
    void *policy_user;
    /* The records stand with the composition, as its justification's do and under the same promise;
     * not with a selection mask. */
    bool keep;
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
    const litryn_line_set *set;
    /* Contiguous arrays for a build without keep. Otherwise NULL. */
    const litryn_font_expansion_line *lines;
    const litryn_font_expansion_opportunity *opportunities;
    const litryn_font_expansion_adjustment *adjustments;
} litryn_font_expansion_view;

/* Reads lines, and the opportunities and adjustments of the line last read, by the numbers that
 * line gives. Zero-initialize and set view. */
typedef struct litryn_font_expansion_reader
{
    const litryn_font_expansion_view *view;
    litryn_line_record_reader records;
} litryn_font_expansion_reader;

static inline litryn_font_expansion_line
litryn_font_expansion_line_at(litryn_font_expansion_reader *r, size_t i)
{
    const size_t at = litryn_line_record_at(r->view->set, &r->records, i);
    const litryn_font_expansion_line *lines = r->records.records[LITRYN_LINE_STREAM_LINES];
    litryn_font_expansion_line l = lines[at];
    l.input_line += r->records.at.line;
    return l;
}

static inline litryn_font_expansion_opportunity
litryn_font_expansion_opportunity_at(const litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_opportunity *all =
        r->records.records[LITRYN_LINE_STREAM_OPPORTUNITIES];
    litryn_font_expansion_opportunity o = all[i];
    o.line += r->records.at.line;
    o.first_cluster += r->records.at.cluster;
    o.measurement_fragment += r->records.at.fragment;
    return o;
}

static inline litryn_font_expansion_adjustment
litryn_font_expansion_adjustment_at(const litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_adjustment *all =
        r->records.records[LITRYN_LINE_STREAM_ADJUSTMENTS];
    litryn_font_expansion_adjustment a = all[i];
    a.line += r->records.at.line;
    a.first_cluster += r->records.at.cluster;
    a.measurement_fragment += r->records.at.fragment;
    return a;
}

/* Owns derived arrays only; borrows justification through destruction. Operational
 * errors preserve *out byte-for-byte; semantic invalid policy publishes NULL.
 * Suppressed clusters are excluded. Word-space deltas are never scaled. Final and
 * forced lines have residual=0 and keep their overfull flag; neither they nor a line that can
 * neither stretch nor shrink have opportunities.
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
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_font_expansion_equal(const litryn_font_expansion_result *,
                                 const litryn_font_expansion_result *);
#endif
