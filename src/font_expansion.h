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

/* Segments of an earlier result to keep (PUBLISHING "Proportionate updates"): paragraph p
 * of this result whose justification segment is the earlier result's justification segment of
 * paragraph q in the composition's runs, taken by reference (the same records), keeps that
 * paragraph's expansion segment when it has one and the same line count. A justification
 * kept by reference is the same input to every line, so the records are the same, moved. The
 * policy must be the earlier build's (the caller's promise, as for the composition copy). */
typedef struct litryn_font_expansion_reuse
{
    const struct litryn_font_expansion_result *previous;
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_font_expansion_reuse;

typedef struct litryn_font_expansion_request
{
    const litryn_justification_result *justification;
    litryn_font_expansion_policy_fn policy; /* NULL: no slice scales and none is listed. */
    void *policy_user;
    const litryn_font_expansion_reuse *reuse; /* Optional; not with a selection mask. */
    /* Store new records in a shared chunk. Reusing an earlier result implies this. */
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
    size_t shared_ranges, shared_lines;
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
    size_t segment_count;
    /* Contiguous arrays for a fresh build without keep or reuse. Otherwise NULL. */
    const litryn_font_expansion_line *lines;
    const litryn_font_expansion_opportunity *opportunities;
    const litryn_font_expansion_adjustment *adjustments;
} litryn_font_expansion_view;

/* All three streams share a last-read paragraph. Zero-initialize and set view. */
typedef struct litryn_font_expansion_reader
{
    const litryn_font_expansion_view *view;
    litryn_line_record_reader records;
} litryn_font_expansion_reader;

static inline litryn_font_expansion_line
litryn_font_expansion_line_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 0, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_line - (p ? p->line : 0);
    const litryn_font_expansion_line *records = s->lines;
    litryn_font_expansion_line l = records[k];
    l.input_line += s->line_delta + (p ? p->line : 0);
    l.first_opportunity += s->opportunity_delta + (p ? p->opportunity : 0);
    l.first_adjustment += s->adjustment_delta + (p ? p->adjustment : 0);
    return l;
}

static inline litryn_font_expansion_opportunity
litryn_font_expansion_opportunity_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 1, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_opportunity - (p ? p->opportunity : 0);
    const litryn_font_expansion_opportunity *records = s->opportunities;
    litryn_font_expansion_opportunity o = records[k];
    o.line += s->line_delta + (p ? p->line : 0);
    o.first_cluster += s->cluster_delta + (p ? p->cluster : 0);
    o.measurement_fragment += s->fragment_delta + (p ? p->fragment : 0);
    return o;
}

static inline litryn_font_expansion_adjustment
litryn_font_expansion_adjustment_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 2, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_adjustment - (p ? p->adjustment : 0);
    const litryn_font_expansion_adjustment *records = s->adjustments;
    litryn_font_expansion_adjustment a = records[k];
    a.line += s->line_delta + (p ? p->line : 0);
    a.opportunity += s->opportunity_delta + (p ? p->opportunity : 0);
    a.first_cluster += s->cluster_delta + (p ? p->cluster : 0);
    a.measurement_fragment += s->fragment_delta + (p ? p->fragment : 0);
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
/* How many of the result's lines it keeps from an earlier result. */
size_t litryn_font_expansion_kept_lines(const litryn_font_expansion_result *);
/* The adjustments that scale: its segments' expanded_fragments, summed. */
size_t litryn_font_expansion_expanded_fragments(const litryn_font_expansion_result *);
/* Whether the result's records are allocated by this allocator (and so may outlive what owns
 * another). */
bool litryn_font_expansion_allocated_by(const litryn_font_expansion_result *, litryn_allocator);
/* Whether every segment of the result is in a shared chunk (it was built with keep). */
bool litryn_font_expansion_keepable(const litryn_font_expansion_result *);
/* A store holds the immutable result beside its input. Drop with litryn_font_expansion_destroy. */
void litryn_font_expansion_retain(litryn_font_expansion_result *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_font_expansion_equal(const litryn_font_expansion_result *,
                                 const litryn_font_expansion_result *);
#endif
