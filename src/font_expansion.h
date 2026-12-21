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
    const litryn_linebreak_result *linebreak;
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
    const struct litryn_font_expansion_segment *segments;
    const size_t *segment_of; /* Per earlier paragraph, its segment or SIZE_MAX. */
    /* The earlier justification's segments and, per earlier paragraph, its segment. */
    const struct litryn_justification_segment *spacing;
    const size_t *spacing_of;
    size_t earlier_paragraphs;
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_font_expansion_reuse;

typedef struct litryn_font_expansion_request
{
    const litryn_justification_result *justification;
    litryn_font_expansion_policy_fn policy; /* NULL: no slice scales and none is listed. */
    void *policy_user;
    const litryn_font_expansion_reuse *reuse; /* Optional; not with a selection mask. */
    /* The result may be kept by a store: its records go to a shared chunk sized exactly. */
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

/* Records kept by reference between results, as the justification's are. */
typedef struct litryn_font_expansion_chunk litryn_font_expansion_chunk;

/* One paragraph's lines and their opportunities and adjustments: records of a chunk as the build
 * that made them numbered them, and what to add to each number to make it this result's. */
typedef struct litryn_font_expansion_segment
{
    const litryn_font_expansion_chunk *chunk;
    const litryn_font_expansion_line *lines;
    const litryn_font_expansion_opportunity *opportunities;
    const litryn_font_expansion_adjustment *adjustments;
    size_t line_count, opportunity_count, adjustment_count;
    /* This result's numbers of the first line, opportunity and adjustment. */
    size_t first_line, first_opportunity, first_adjustment;
    size_t line_delta, opportunity_delta, adjustment_delta, cluster_delta, fragment_delta;
    /* This result's numbers of the paragraph's first composed cluster and measurement fragment
     * (SIZE_MAX none), as its justification segment states them. */
    size_t first_cluster, first_fragment;
    /* Of its adjustments, those that scale (a nonzero advance), counted when its records were
     * made. */
    size_t expanded_fragments;
    size_t overfull_lines; /* Lines past their targets after expansion. */
} litryn_font_expansion_segment;

/* A segment's record k numbered as its result numbers it. Unsigned sums wrap to each number. */
static inline litryn_font_expansion_line
litryn_font_expansion_segment_line(const litryn_font_expansion_segment *s, size_t k)
{
    litryn_font_expansion_line l = s->lines[k];
    l.input_line += s->line_delta;
    l.first_opportunity += s->opportunity_delta;
    l.first_adjustment += s->adjustment_delta;
    return l;
}

static inline litryn_font_expansion_opportunity
litryn_font_expansion_segment_opportunity(const litryn_font_expansion_segment *s, size_t k)
{
    litryn_font_expansion_opportunity o = s->opportunities[k];
    o.line += s->line_delta;
    o.first_cluster += s->cluster_delta;
    o.measurement_fragment += s->fragment_delta;
    return o;
}

static inline litryn_font_expansion_adjustment
litryn_font_expansion_segment_adjustment(const litryn_font_expansion_segment *s, size_t k)
{
    litryn_font_expansion_adjustment a = s->adjustments[k];
    a.line += s->line_delta;
    a.opportunity += s->opportunity_delta;
    a.first_cluster += s->cluster_delta;
    a.measurement_fragment += s->fragment_delta;
    return a;
}

typedef struct litryn_font_expansion_view
{
    const litryn_justification_result *justification;
    size_t line_count, opportunity_count, adjustment_count;
    size_t overfull_lines;
    /* The records by paragraph, in order: read them through a litryn_font_expansion_reader. */
    const litryn_font_expansion_segment *segments;
    size_t segment_count;
    /* The records as one array each when one build made them all as numbered here (a result
     * that keeps no segment of another), else NULL. */
    const litryn_font_expansion_line *lines;
    const litryn_font_expansion_opportunity *opportunities;
    const litryn_font_expansion_adjustment *adjustments;
} litryn_font_expansion_view;

/* Reads a view's records by number, in constant time while reading in order: it keeps the
 * segment of the last read of each kind. Zero-initialize, then set view. */
typedef struct litryn_font_expansion_reader
{
    const litryn_font_expansion_view *view;
    size_t line, opportunity, adjustment; /* Segment of the last read. */
} litryn_font_expansion_reader;

/* The segment holding record i of a kind (0 lines, 1 opportunities, 2 adjustments); i is in
 * range (the caller checks against the view's count). */
static inline const litryn_font_expansion_segment *
litryn_font_expansion_seek(litryn_font_expansion_reader *r, unsigned kind, size_t i)
{
    const litryn_font_expansion_segment *g = r->view->segments;
    size_t *at = kind == 0 ? &r->line : kind == 1 ? &r->opportunity : &r->adjustment;
#define EXPANSION_FIRST_(x) \
    (kind == 0 ? (x).first_line : kind == 1 ? (x).first_opportunity : (x).first_adjustment)
#define EXPANSION_COUNT_(x) \
    (kind == 0 ? (x).line_count : kind == 1 ? (x).opportunity_count : (x).adjustment_count)
    if (*at < r->view->segment_count && i >= EXPANSION_FIRST_(g[*at]) &&
        i - EXPANSION_FIRST_(g[*at]) < EXPANSION_COUNT_(g[*at]))
    {
        return &g[*at];
    }
    if (*at + 1 < r->view->segment_count && i >= EXPANSION_FIRST_(g[*at + 1]) &&
        i - EXPANSION_FIRST_(g[*at + 1]) < EXPANSION_COUNT_(g[*at + 1]))
    {
        return &g[++*at];
    }
    size_t lo = 0;
    size_t hi = r->view->segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (EXPANSION_FIRST_(g[mid]) <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    /* The last segment starting at or before i holds it: an empty segment is followed by one
     * starting at the same number. */
#undef EXPANSION_FIRST_
#undef EXPANSION_COUNT_
    *at = lo;
    return &g[lo];
}

static inline litryn_font_expansion_line
litryn_font_expansion_line_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_segment *g = litryn_font_expansion_seek(r, 0, i);
    return litryn_font_expansion_segment_line(g, i - g->first_line);
}

static inline litryn_font_expansion_opportunity
litryn_font_expansion_opportunity_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_segment *g = litryn_font_expansion_seek(r, 1, i);
    return litryn_font_expansion_segment_opportunity(g, i - g->first_opportunity);
}

static inline litryn_font_expansion_adjustment
litryn_font_expansion_adjustment_at(litryn_font_expansion_reader *r, size_t i)
{
    const litryn_font_expansion_segment *g = litryn_font_expansion_seek(r, 2, i);
    return litryn_font_expansion_segment_adjustment(g, i - g->first_adjustment);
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
/* A segment's chunk, one more reference (kept by a store across results), or one fewer. */
void litryn_font_expansion_chunk_retain(const litryn_font_expansion_chunk *);
void litryn_font_expansion_chunk_release(const litryn_font_expansion_chunk *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_font_expansion_equal(const litryn_font_expansion_result *,
                                 const litryn_font_expansion_result *);
#endif
