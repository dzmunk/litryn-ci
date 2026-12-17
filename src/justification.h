#ifndef LITRYN_JUSTIFICATION_H
#define LITRYN_JUSTIFICATION_H
#include "line_compose.h"

typedef enum litryn_spacing_kind
{
    LITRYN_SPACING_WORD_SPACE = 0,
    /* A cluster of inline maths holding stretchable spaces (litryn_math_glue): their capacity is
     * TeX's, never the spacing policy's, and is taken in the same proportion as word spaces'. */
    LITRYN_SPACING_MATH_GLUE
} litryn_spacing_kind;

typedef enum litryn_spacing_space
{
    LITRYN_SPACING_ORDINARY_SPACE = 0,
    LITRYN_SPACING_EXPLICIT_SPACE,
    LITRYN_SPACING_GENERATED_SPACE
} litryn_spacing_space;

typedef enum litryn_spacing_adjustment_kind
{
    LITRYN_SPACING_LINE_END_SUPPRESSION = 0,
    LITRYN_SPACING_WORD_SPACE_JUSTIFICATION,
    /* What a maths cluster's spaces take together, split among them by litryn_math_glue_shift. */
    LITRYN_SPACING_MATH_GLUE_JUSTIFICATION
} litryn_spacing_adjustment_kind;

typedef struct litryn_spacing_policy_request
{
    const litryn_linebreak_result *linebreak; /* Immutable typography authority. */
    size_t paragraph, line_start, line_end; /* Logical line identity, stable before publication. */
    size_t cluster; /* Ordinal within this candidate line, not a final array index. */
    litryn_spacing_space space;
    litryn_line_discretionary_origin origin;
    size_t logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    unsigned char level;
    litryn_typesetting_direction direction;
    int64_t design_advance;
    litryn_u32 units_per_em;
    bool line_end_suppressed;
} litryn_spacing_policy_request;

typedef struct litryn_spacing_capacity
{
    bool adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_spacing_capacity;

/* Synchronous, deterministic, no mutation/reentrancy into the active operation.
 * Context lives through build; no callback-owned pointer is retained. Fixed spaces
 * return adjustable=false and zero capacities. Negative or inconsistent capacities
 * are semantic INVALID_POLICY. Suppressed spaces are inspected but never adjustable. */
typedef litryn_result (*litryn_spacing_policy_fn)(void *user,
                                                  const litryn_spacing_policy_request *request,
                                                  litryn_spacing_capacity *out);

/* ORIGINAL-space facts. The ordinary intrinsic entry point admits only original
 * metrics; the optimizer's separately opted-in reconstructed-space entry point
 * admits actual reconstructed ORIGINAL metrics. Never generated/replaced mappings.
 * No candidate identity/ordinal is exposed. Certificates below explicitly govern
 * whether ordinary policy inspection may be omitted for each suppression state. */
typedef struct litryn_spacing_intrinsic_request
{
    const litryn_linebreak_result *linebreak;
    litryn_spacing_space space;
    litryn_line_discretionary_origin origin;
    size_t logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    unsigned char level;
    litryn_typesetting_direction direction;
    int64_t design_advance;
    litryn_u32 units_per_em;
} litryn_spacing_intrinsic_request;

typedef struct litryn_spacing_intrinsic_certificate
{
    /* True: ordinary policy succeeds with this valid capacity for every candidate
     * where this exact ORIGINAL space is unsuppressed, independent of line identity.
     * False: capacity must be all zero; unsuppressed edges use exact evaluation. */
    bool unsuppressed_valid;
    litryn_spacing_capacity capacity;
    /* True: ordinary policy succeeds with valid data whenever this ordinary space
     * is suppressed. Its numerical capacity is irrelevant. False routes those edges
     * through exact evaluation. Explicit spaces are never suppressed. */
    bool suppressed_valid;
} litryn_spacing_intrinsic_certificate;

/* Each certificate may be withheld independently. Line-dependent behavior must not
 * be certified unless the guarantee holds for every corresponding candidate.
 * Operational callback errors are fatal; malformed certificates are semantic
 * INVALID_INTRINSIC_POLICY. Changed/generated spaces use only ordinary policy.
 * A patch ORIGINAL space may reuse indexed facts only after complete equality of
 * the ordinary request fields, including mapping, metrics and suppression state.
 * Selected fast lines verify unsuppressed capacities individually; ordinary final
 * justification concretely validates selected suppressed states. */
typedef litryn_result (*litryn_spacing_intrinsic_policy_fn)(
    void *, const litryn_spacing_intrinsic_request *, litryn_spacing_intrinsic_certificate *);

/* Stable pre-adjustment physical edge facts. The suppression interval is a
 * contiguous cluster suffix (SIZE_MAX/0 when absent). Views are operation-local. */
typedef struct litryn_optical_fitting_request
{
    const litryn_line_compose_view *composition;
    size_t line, first_suppressed, after_suppressed;
    size_t line_in_paragraph; /* The line's number in its paragraph, its first 0. */
} litryn_optical_fitting_request;

/* Which edges of a line that is not justified hang past its measure: the edge it is aligned to,
 * or both of a centred one (TEXT_COMPOSITION "Optical margin alignment"). */
typedef enum litryn_optical_fitting_edge
{
    LITRYN_OPTICAL_FITTING_START,
    LITRYN_OPTICAL_FITTING_CENTER,
    LITRYN_OPTICAL_FITTING_END
} litryn_optical_fitting_edge;

typedef struct litryn_optical_fitting_allowance
{
    litryn_layout_unit left, right;
    bool justify; /* Both edges on soft lines; otherwise those of `placement`. */
    litryn_optical_fitting_edge placement;
} litryn_optical_fitting_allowance;

/* What a line not optically justified adds to its target: its aligned edge's allowance (logical
 * start or end, by its paragraph's direction), or both of a centred line's. */
static inline litryn_layout_unit
litryn_optical_fitting_unjustified(const litryn_optical_fitting_allowance *a, bool right_to_left)
{
    switch (a->placement)
    {
        case LITRYN_OPTICAL_FITTING_CENTER:
            return a->left + a->right;
        case LITRYN_OPTICAL_FITTING_END:
            return right_to_left ? a->left : a->right;
        case LITRYN_OPTICAL_FITTING_START:
        default:
            return right_to_left ? a->right : a->left;
    }
}

/* Synchronous immutable policy. Both allowances must be nonnegative. Ordinary
 * replay must return identical facts for an identical composed line/suppression.
 * The service owns target arithmetic; the callback cannot replace body measure. */
typedef litryn_result (*litryn_optical_fitting_fn)(void *, const litryn_optical_fitting_request *,
                                                   litryn_optical_fitting_allowance *);

/* Segments of an earlier result to keep: paragraph p of this composition whose lines were copied
 * from paragraph map[p] of the earlier one (SIZE_MAX none) keeps that paragraph's segment,
 * segments[segment_of[map[p]]], when it has one and the same line and cluster counts. The request's
 * policies must be the earlier build's (the caller's promise, as for the composition copy). */
typedef struct litryn_justification_reuse
{
    const struct litryn_justification_segment *segments;
    const size_t *segment_of; /* Per earlier paragraph, its segment or SIZE_MAX. */
    /* Per earlier paragraph, as that build read its request: litryn_justification_flags. */
    const unsigned char *flags;
    size_t earlier_paragraphs;
    const size_t *map;
    size_t paragraph_count;
} litryn_justification_reuse;

typedef struct litryn_justification_request
{
    const litryn_line_compose_result *composition;
    litryn_spacing_policy_fn policy; /* NULL: zero capacity, suppression still applies. */
    void *policy_user;
    litryn_optical_fitting_fn fitting; /* NULL preserves every legacy target. */
    void *fitting_user;
    /* Explicit logical-start alignment: suppression and optical start fitting
     * remain active, but no line stretches/shrinks. Policy capacities must be
     * absent rather than silently discarded. */
    bool start_aligned;
    /* Optional complete immutable paragraph inventory. Local start alignment
     * bypasses adjustment callbacks; optical enablement is independent. */
    const bool *paragraph_start_aligned, *paragraph_fitting;
    size_t paragraph_count;
    /* `full-justify` (LANGUAGE §6): a nonempty last or forced line of a justified paragraph is
     * justified too. Per paragraph beside the inventory above; NULL there is none. */
    bool justify_last;
    const bool *paragraph_justify_last;
    const litryn_justification_reuse *reuse; /* Optional. */
    /* Optional, by composed line: the part of a justified line's adjustment that glyph scaling
     * takes before word spacing (TEXT_COMPOSITION "Justification ranges"), signed as the
     * adjustment; word spacing takes what remains, within its capacity, and leaves the rest as
     * the line's residual. Lines past the count, and every line without one, take none. */
    const litryn_layout_unit *scaled_first;
    size_t scaled_first_count;
    /* Where the composition opens inside a paragraph (a candidate line's), its first line's number
     * there (litryn_optical_fitting_request.line_in_paragraph); zero otherwise. */
    size_t first_line_in_paragraph;
    /* The result may be kept by a store: its records go to a shared chunk sized exactly. */
    bool keep;
} litryn_justification_request;

typedef struct litryn_spacing_opportunity
{
    size_t line, cluster;
    litryn_spacing_kind kind;
    litryn_spacing_space space;
    litryn_line_discretionary_origin origin;
    int64_t design_advance;
    bool line_end_suppressed, adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_spacing_opportunity;

typedef struct litryn_spacing_adjustment
{
    size_t line, cluster, cluster_count;
    size_t opportunity; /* SIZE_MAX for a fragment's fixed suppression range. */
    size_t measurement_fragment;
    litryn_spacing_adjustment_kind kind;
    litryn_layout_unit advance_delta;
} litryn_spacing_adjustment;

typedef struct litryn_justification_line
{
    size_t input_line;
    litryn_layout_unit natural_advance, effective_natural_advance, target_advance;
    litryn_layout_unit total_stretch, total_shrink;
    /* The part of total_stretch and total_shrink inline maths' spaces give (LANGUAGE "Maths"). */
    litryn_layout_unit math_stretch, math_shrink;
    litryn_layout_unit requested_adjustment, applied_adjustment, residual, final_advance;
    size_t first_opportunity, opportunity_count, first_adjustment, adjustment_count;
    bool justified, underfull, overfull, composition_overfull;
    bool optically_fitted, optical_justify;
    litryn_layout_unit optical_left, optical_right;
} litryn_justification_line;

typedef struct litryn_justification_work
{
    size_t lines, soft_lines, ragged_lines, clusters, scalars, mappings;
    size_t word_spaces, ordinary_spaces, explicit_spaces, generated_spaces;
    size_t suppressed_spaces, policy_calls, adjustable_opportunities;
    size_t stretch_distributions, shrink_distributions, adjustments;
    size_t fragments_recomputed, glyph_advances, underfull_lines, overfull_lines;
    size_t peak_opportunities;
} litryn_justification_work;

typedef enum litryn_justification_outcome
{
    LITRYN_JUSTIFICATION_READY = 0,
    LITRYN_JUSTIFICATION_INVALID_POLICY
} litryn_justification_outcome;
typedef struct litryn_justification_result litryn_justification_result;

typedef struct litryn_justification_report
{
    litryn_justification_outcome outcome;
    litryn_justification_result *result;
    size_t line, cluster; /* SIZE_MAX on READY; malformed policy location otherwise. */
    litryn_justification_work work;
} litryn_justification_report;

/* Records kept by reference between results (PUBLISHING "Proportionate updates"). */
typedef struct litryn_justification_chunk litryn_justification_chunk;

/* One paragraph's lines and their opportunities and adjustments: records of a chunk as the build
 * that made them numbered them, and what to add to each number to make it this result's. */
typedef struct litryn_justification_segment
{
    const litryn_justification_chunk *chunk;
    const litryn_justification_line *lines;
    const litryn_spacing_opportunity *opportunities;
    const litryn_spacing_adjustment *adjustments;
    size_t line_count, opportunity_count, adjustment_count;
    /* This result's numbers of the first line, opportunity and adjustment. */
    size_t first_line, first_opportunity, first_adjustment;
    size_t line_delta, opportunity_delta, adjustment_delta, cluster_delta, fragment_delta;
    /* Of its adjustments, the word spaces a justified line moved (a nonzero advance), counted
     * when its records were made. */
    size_t adjusted_spaces;
    /* This result's numbers of the paragraph's first composed cluster and measurement fragment
     * (SIZE_MAX none): what a later result moves the paragraph by. */
    size_t first_cluster, first_fragment;
} litryn_justification_segment;

/* A segment's record k numbered as its result numbers it. Unsigned sums wrap to each number. */
static inline litryn_justification_line
litryn_justification_segment_line(const litryn_justification_segment *s, size_t k)
{
    litryn_justification_line l = s->lines[k];
    l.input_line += s->line_delta;
    l.first_opportunity += s->opportunity_delta;
    l.first_adjustment += s->adjustment_delta;
    return l;
}

static inline litryn_spacing_opportunity
litryn_justification_segment_opportunity(const litryn_justification_segment *s, size_t k)
{
    litryn_spacing_opportunity o = s->opportunities[k];
    o.line += s->line_delta;
    o.cluster = o.cluster == SIZE_MAX ? SIZE_MAX : o.cluster + s->cluster_delta;
    return o;
}

static inline litryn_spacing_adjustment
litryn_justification_segment_adjustment(const litryn_justification_segment *s, size_t k)
{
    litryn_spacing_adjustment a = s->adjustments[k];
    a.line += s->line_delta;
    a.cluster = a.cluster == SIZE_MAX ? SIZE_MAX : a.cluster + s->cluster_delta;
    a.opportunity = a.opportunity == SIZE_MAX ? SIZE_MAX : a.opportunity + s->opportunity_delta;
    a.measurement_fragment =
        a.measurement_fragment == SIZE_MAX ? SIZE_MAX : a.measurement_fragment + s->fragment_delta;
    return a;
}

typedef struct litryn_justification_view
{
    const litryn_line_compose_result *composition;
    size_t line_count, opportunity_count, adjustment_count;
    /* The records by paragraph, in order: read them through a litryn_justification_reader. */
    const struct litryn_justification_segment *segments;
    size_t segment_count;
    /* The records as one array each when one build made them all as numbered here (a result
     * that keeps no segment of another), else NULL: for callers that want arrays, such as
     * tests of a fresh build. */
    const litryn_justification_line *lines;
    const litryn_spacing_opportunity *opportunities;
    const litryn_spacing_adjustment *adjustments;
} litryn_justification_view;

/* Reads a view's records by number, in constant time while reading in order: it keeps the
 * segment of the last read of each kind. Zero-initialize, then set view. */
typedef struct litryn_justification_reader
{
    const litryn_justification_view *view;
    size_t line, opportunity, adjustment; /* Segment of the last read. */
} litryn_justification_reader;

/* The segment holding record i of a kind (0 lines, 1 opportunities, 2 adjustments); i is in
 * range (the caller checks against the view's count). */
static inline const litryn_justification_segment *
litryn_justification_seek(litryn_justification_reader *r, unsigned kind, size_t i)
{
    const litryn_justification_segment *g = r->view->segments;
    size_t *at = kind == 0 ? &r->line : kind == 1 ? &r->opportunity : &r->adjustment;
#define JUSTIFICATION_FIRST_(x) \
    (kind == 0 ? (x).first_line : kind == 1 ? (x).first_opportunity : (x).first_adjustment)
#define JUSTIFICATION_COUNT_(x) \
    (kind == 0 ? (x).line_count : kind == 1 ? (x).opportunity_count : (x).adjustment_count)
    if (*at < r->view->segment_count && i >= JUSTIFICATION_FIRST_(g[*at]) &&
        i - JUSTIFICATION_FIRST_(g[*at]) < JUSTIFICATION_COUNT_(g[*at]))
    {
        return &g[*at];
    }
    if (*at + 1 < r->view->segment_count && i >= JUSTIFICATION_FIRST_(g[*at + 1]) &&
        i - JUSTIFICATION_FIRST_(g[*at + 1]) < JUSTIFICATION_COUNT_(g[*at + 1]))
    {
        return &g[++*at];
    }
    size_t lo = 0;
    size_t hi = r->view->segment_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (JUSTIFICATION_FIRST_(g[mid]) <= i)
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
#undef JUSTIFICATION_FIRST_
#undef JUSTIFICATION_COUNT_
    *at = lo;
    return &g[lo];
}

static inline litryn_justification_line litryn_justification_line_at(litryn_justification_reader *r,
                                                                     size_t i)
{
    const litryn_justification_segment *g = litryn_justification_seek(r, 0, i);
    return litryn_justification_segment_line(g, i - g->first_line);
}

static inline litryn_spacing_opportunity
litryn_justification_opportunity_at(litryn_justification_reader *r, size_t i)
{
    const litryn_justification_segment *g = litryn_justification_seek(r, 1, i);
    return litryn_justification_segment_opportunity(g, i - g->first_opportunity);
}

static inline litryn_spacing_adjustment
litryn_justification_adjustment_at(litryn_justification_reader *r, size_t i)
{
    const litryn_justification_segment *g = litryn_justification_seek(r, 2, i);
    return litryn_justification_segment_adjustment(g, i - g->first_adjustment);
}

/* A maths cluster's stretchable spaces (its LITRYN_TYPESETTING_GLYPH_MATH_GLUE records among
 * `glyphs`) at its run's materialized size: their stretch and shrink, each space's rounded once
 * (round(grid * size / (units_per_em * LITRYN_MATH_GRID))), summed. */
litryn_result litryn_math_glue_capacity(const litryn_typesetting_glyph *glyphs, size_t count,
                                        litryn_layout_unit size, litryn_u32 units_per_em,
                                        litryn_layout_unit *stretch, litryn_layout_unit *shrink);
/* How far a justified line's change `delta` to a maths cluster's spaces (its
 * LITRYN_SPACING_MATH_GLUE_JUSTIFICATION advance, within the capacity above) moves what stands
 * after `segment` of them: the change split among them in proportion to each one's capacity,
 * cumulatively and rounded down, as justification splits a line's among its opportunities; so
 * the shift after the last is the whole change. */
litryn_result litryn_math_glue_shift(const litryn_typesetting_glyph *glyphs, size_t count,
                                     litryn_layout_unit size, litryn_u32 units_per_em,
                                     litryn_layout_unit delta, unsigned segment,
                                     litryn_layout_unit *out);

/* Owns only derived records; borrows composition and its lower immutable chain.
 * Nonempty SOFT_WRAP lines participate in requested/residual accounting (even
 * with NULL policy). Empty/final/forced lines are ragged, residual=0, except a nonempty one of a
 * justify_last paragraph, which is justified as a soft line is. Overfull
 * still records final width > measure; composition_overfull is preserved separately.
 * Fixed suppression records aggregate whole suffix ranges per measurement fragment.
 * Operational failure preserves *out; semantic refusal publishes no result. */
litryn_result litryn_justification_build(litryn_allocator allocator,
                                         const litryn_justification_request *request,
                                         litryn_justification_report *out);
void litryn_justification_destroy(litryn_justification_result *result);
litryn_result litryn_justification_get(const litryn_justification_result *result,
                                       litryn_justification_view *out);
/* What a request asks of paragraph p beyond its policies: 1 start aligned, 2 optically fitted,
 * 4 its last and forced lines justified. */
unsigned char litryn_justification_flags(const litryn_justification_request *, size_t paragraph);
/* How many of the result's lines it keeps from an earlier result. */
size_t litryn_justification_kept_lines(const litryn_justification_result *);
/* The word spaces its justified lines moved: its segments' adjusted_spaces, summed. */
size_t litryn_justification_adjusted_spaces(const litryn_justification_result *);
/* Whether every segment of the result is in a shared chunk (it was built with keep). */
bool litryn_justification_keepable(const litryn_justification_result *);
/* Whether the result's records are allocated by this allocator (and so may outlive what owns
 * another). */
bool litryn_justification_allocated_by(const litryn_justification_result *, litryn_allocator);
/* A segment's chunk, one more reference (kept by a store across results), or one fewer. */
void litryn_justification_chunk_retain(const litryn_justification_chunk *);
void litryn_justification_chunk_release(const litryn_justification_chunk *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_justification_equal(const litryn_justification_result *,
                                const litryn_justification_result *);
#endif
