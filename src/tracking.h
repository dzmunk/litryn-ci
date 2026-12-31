#ifndef LITRYN_TRACKING_H
#define LITRYN_TRACKING_H
#include "font_expansion.h"

/* Intrinsic immutable cluster facts. Display bytes borrow the lower composition;
 * callback arguments are synchronous. No publication ordinal or backend token. No line's glyph
 * scaling enters them, so a pair's capacity is the same in every line that holds the pair. */
typedef struct litryn_tracking_cluster
{
    const unsigned char *display_utf8;
    size_t display_length, logical_start, logical_length;
    litryn_line_compose_affinity affinity;
    litryn_u32 origin_mask;
    litryn_typesetting_key key;
    litryn_typesetting_face face;
    litryn_typesetting_script script;
    litryn_typesetting_direction shaping_direction, final_direction;
    unsigned char final_level;
    litryn_u32 units_per_em;
    int64_t design_advance;
    litryn_layout_unit natural_advance;
} litryn_tracking_cluster;

typedef struct litryn_tracking_policy_request
{
    size_t paragraph;
    const litryn_typesetting_result *typesetting;
    litryn_tracking_cluster left, right; /* Physical neighbors in final visual order. */
} litryn_tracking_policy_request;

typedef struct litryn_tracking_capacity
{
    bool adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_tracking_capacity;

/* Deterministic, synchronous, no mutation/reentrancy. Capacities must be
 * nonnegative; nonadjustable requires both zero. Shrink may intentionally overlap
 * glyph geometry; no outline-derived or arbitrary local shrink bound is imposed. */
typedef litryn_result (*litryn_tracking_policy_fn)(void *, const litryn_tracking_policy_request *,
                                                   litryn_tracking_capacity *);

/* The lines that the request's expansion took from `previous`'s move as they did there, their
 * records taken by reference and moved with them: every line's input is the same. The policy must
 * be the earlier build's (the caller's promise, as for the expansion). */
typedef struct litryn_tracking_reuse
{
    const struct litryn_tracking_result *previous; /* Built with a policy and `keep`. */
    /* Those the expansion was built with from the one `previous` borrows. */
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_tracking_reuse;

typedef struct litryn_tracking_request
{
    const litryn_font_expansion_result *expansion;
    litryn_tracking_policy_fn policy; /* NULL: no pair can move and none is listed. */
    void *policy_user;
    const litryn_tracking_reuse *reuse; /* Optional; not with a selection mask. */
    bool keep; /* Later results may take lines from this one. Taking some implies it. */
} litryn_tracking_request;

/* A pair of physical neighbours: what the policy was told of each, litryn_tracking_describe says.
 */
typedef struct litryn_tracking_opportunity
{
    size_t line, left_cluster, right_cluster;
    bool adjustable;
    litryn_layout_unit stretch, shrink;
} litryn_tracking_opportunity;

typedef struct litryn_tracking_adjustment
{
    size_t line, opportunity, left_cluster, right_cluster;
    litryn_layout_unit advance_delta; /* Additive physical separation, never scaled. */
} litryn_tracking_adjustment;

typedef struct litryn_tracking_line
{
    size_t input_line, first_opportunity, opportunity_count, first_adjustment, adjustment_count;
    litryn_layout_unit expansion_final_advance, requested_residual, total_stretch, total_shrink;
    litryn_layout_unit applied_tracking, final_advance, residual;
    bool tracked, underfull, overfull;
} litryn_tracking_line;

typedef struct litryn_tracking_work
{
    size_t kept_ranges, kept_lines; /* Taken by reference, in so many ranges; not in `lines`. */
    size_t lines, eligible_lines, visual_clusters_examined, suppression_adjustments_examined;
    size_t suppressed_clusters_skipped, opportunities, policy_calls, adjustable_opportunities;
    size_t stretch_lines, shrink_lines, adjustments, tracked_boundaries;
    size_t glyphs_inspected, mappings_inspected, peak_opportunities;
} litryn_tracking_work;

typedef enum litryn_tracking_outcome
{
    LITRYN_TRACKING_READY = 0,
    LITRYN_TRACKING_INVALID_POLICY
} litryn_tracking_outcome;
typedef struct litryn_tracking_result litryn_tracking_result;

typedef struct litryn_tracking_report
{
    litryn_tracking_outcome outcome;
    litryn_tracking_result *result;
    size_t line, opportunity; /* SIZE_MAX on READY. */
    litryn_tracking_work work;
} litryn_tracking_report;

typedef struct litryn_tracking_view
{
    const litryn_font_expansion_result *expansion;
    /* With no policy, the expansion's segments already hold every value; else NULL. */
    const litryn_font_expansion_view *untracked;
    size_t line_count, opportunity_count, adjustment_count;
    size_t overfull_lines;
    const litryn_line_directory *directory;
    /* Contiguous arrays for a fresh build without keep or reuse. Otherwise NULL. */
    const litryn_tracking_line *lines;
    const litryn_tracking_opportunity *opportunities;
    const litryn_tracking_adjustment *adjustments;
} litryn_tracking_view;

/* All three streams share the row last read. Zero-initialize and set view. */
typedef struct litryn_tracking_reader
{
    const litryn_tracking_view *view;
    litryn_line_record_reader records; /* The expansion's in an untracked view. */
} litryn_tracking_reader;

/* A caller already reading the expansion may supply its line to avoid a second
 * lookup. Expansion and tracking use the same target and eligibility for residuals. */
static inline litryn_tracking_line litryn_tracking_read_line(litryn_tracking_reader *r, size_t i,
                                                             const litryn_font_expansion_line *e)
{
    if (!r->view->untracked)
    {
        const litryn_tracking_line *stored =
            litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_LINES, i);
        litryn_tracking_line l = *stored;
        l.input_line += r->records.line;
        l.first_opportunity += r->records.opportunity;
        l.first_adjustment += r->records.adjustment;
        return l;
    }
    litryn_font_expansion_line line;
    if (!e)
    {
        litryn_font_expansion_reader reader = {.view = r->view->untracked, .records = r->records};
        line = litryn_font_expansion_line_at(&reader, i);
        r->records = reader.records;
        e = &line;
    }
    return (litryn_tracking_line){.input_line = e->input_line,
                                  .expansion_final_advance = e->final_advance,
                                  .requested_residual = e->residual,
                                  .final_advance = e->final_advance,
                                  .residual = e->residual,
                                  .underfull = e->underfull,
                                  .overfull = e->overfull};
}

static inline litryn_tracking_line litryn_tracking_line_at(litryn_tracking_reader *r, size_t i)
{
    return litryn_tracking_read_line(r, i, NULL);
}

static inline litryn_tracking_opportunity litryn_tracking_opportunity_at(litryn_tracking_reader *r,
                                                                         size_t i)
{
    const litryn_tracking_opportunity *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_OPPORTUNITIES, i);
    litryn_tracking_opportunity o = *stored;
    o.line += r->records.line;
    o.left_cluster += r->records.cluster;
    o.right_cluster += r->records.cluster;
    return o;
}

static inline litryn_tracking_adjustment litryn_tracking_adjustment_at(litryn_tracking_reader *r,
                                                                       size_t i)
{
    const litryn_tracking_adjustment *stored =
        litryn_line_record(r->view->directory, &r->records, LITRYN_LINE_STREAM_ADJUSTMENTS, i);
    litryn_tracking_adjustment a = *stored;
    a.line += r->records.line;
    a.opportunity += r->records.opportunity;
    a.left_cluster += r->records.cluster;
    a.right_cluster += r->records.cluster;
    return a;
}

/* Owns immutable records, borrows expansion/lower chain through destruction.
 * Only nonempty SOFT_WRAP lines have opportunities. A suppressed cluster and a
 * change of bidi level break adjacency; no line-edge pairs or bridges are
 * fabricated. Final/forced lines retain expansion width, with residual=0.
 * Operational errors preserve *out; semantic invalid capacity publishes NULL.
 * Source/CST is not required.
 * A future geometry consumer accumulates signed deltas in physical visual order,
 * independently of glyph expansion scales and word-space displacement. */
litryn_result litryn_tracking_build(litryn_allocator, const litryn_tracking_request *,
                                    litryn_tracking_report *);
/* Cluster `cluster` of a composition as a policy is told it, the glyphs and mappings read for that
 * added to the work. */
litryn_result litryn_tracking_describe(const litryn_line_compose_view *, size_t cluster,
                                       litryn_tracking_cluster *, litryn_tracking_work *);
void litryn_tracking_destroy(litryn_tracking_result *);
litryn_result litryn_tracking_get(const litryn_tracking_result *, litryn_tracking_view *);
/* NULL preserves the ordinary route; otherwise count equals the current paragraph
 * count. False paragraphs retain identity refinement and execute no policy. */
litryn_result litryn_tracking_build_selected(litryn_allocator, const litryn_tracking_request *,
                                             const bool *, size_t, litryn_tracking_report *);
/* Whether the result's records are allocated by this allocator (and so may outlive what owns
 * another). */
bool litryn_tracking_allocated_by(const litryn_tracking_result *, litryn_allocator);
/* Whether later results may take lines from it: it was built with keep, or has none. */
bool litryn_tracking_keepable(const litryn_tracking_result *);
/* A store holds the immutable result beside its input. Drop with litryn_tracking_destroy. */
void litryn_tracking_retain(litryn_tracking_result *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_tracking_equal(const litryn_tracking_result *, const litryn_tracking_result *);
#endif
