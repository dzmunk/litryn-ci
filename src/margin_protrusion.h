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
    const litryn_linebreak_result *linebreak;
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
    /* Optional: the result built on the composition this one's patched, or on one whose lines
     * that one's equal (litryn_line_compose_patch, by origin). Each line the patch kept, at the
     * same final advance, takes its records from there by reference, moved by the patch's
     * differences; only its records are read, so its borrowed chain may be gone. Any other previous
     * is ignored. */
    litryn_margin_protrusion_result *previous;
} litryn_margin_protrusion_request;

typedef struct litryn_margin_protrusion_opportunity
{
    size_t line, cluster, display_start, display_length;
    litryn_margin_protrusion_geometry geometry;
    bool enabled;
    litryn_layout_unit amount;
    litryn_margin_protrusion_source source;
} litryn_margin_protrusion_opportunity;

typedef struct litryn_margin_protrusion_adjustment
{
    size_t line, opportunity, cluster;
    litryn_margin_protrusion_side side;
    litryn_layout_unit amount;
} litryn_margin_protrusion_adjustment;

typedef struct litryn_margin_protrusion_line
{
    size_t input_line;
    litryn_layout_unit logical_final_advance, left_protrusion, right_protrusion, optical_advance;
    bool has_left, has_right;
    litryn_margin_protrusion_source left_source, right_source; /* NO_SOURCE when absent. */
    size_t left_cluster, right_cluster;                        /* SIZE_MAX when absent. */
    size_t first_opportunity, opportunity_count, first_adjustment, adjustment_count;
} litryn_margin_protrusion_line;

typedef struct litryn_margin_protrusion_work
{
    size_t lines, nonempty_lines, visual_clusters_examined, suppression_adjustments_examined;
    size_t edge_opportunities, policy_calls, enabled_edges, adjustments;
    size_t glyphs_inspected, mappings_inspected, suppressed_clusters_skipped, left_edges,
        right_edges;
    size_t expansion_adjustments_examined;
    size_t
        carried_lines; /* Taken from `previous` by reference, not examined (nor counted above). */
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
    size_t line, opportunity; /* SIZE_MAX on READY; opportunity SIZE_MAX for combined refusal. */
    litryn_margin_protrusion_work work;
} litryn_margin_protrusion_report;

/* A result's lines, opportunities and adjustments are pieces: ranges of records in results that
 * share them by reference. A result built on its composition's patch takes every line the patch
 * kept from the result before it this way instead of copying it, and holds only the rest. */
enum
{
    LITRYN_MARGIN_PROTRUSION_LINES,
    LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES,
    LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS,
    LITRYN_MARGIN_PROTRUSION_KINDS
};

typedef struct litryn_margin_protrusion_piece
{
    /* The result holding its records, and that result's arrays. */
    const litryn_margin_protrusion_result *holder;
    const litryn_margin_protrusion_line *lines;
    const litryn_margin_protrusion_opportunity *opportunities;
    const litryn_margin_protrusion_adjustment *adjustments;
    /* Of each kind: the view's number of the piece's first record, that record's index in the
     * holder's array, and what the view adds to the record's numbers of that kind. Sums wrap. */
    size_t start[LITRYN_MARGIN_PROTRUSION_KINDS], at[LITRYN_MARGIN_PROTRUSION_KINDS];
    size_t move[LITRYN_MARGIN_PROTRUSION_KINDS];
    size_t clusters, bytes, logical; /* Added to clusters, display bytes and logical offsets. */
    /* Its records were built on another composition: an opportunity's key is read again from the
     * view's (a key's strings are ranges of its evaluation's pool). */
    bool rekey;
} litryn_margin_protrusion_piece;

typedef struct litryn_margin_protrusion_view
{
    const litryn_margin_protrusion_result *result;
    const litryn_tracking_result *tracking;
    size_t line_count, opportunity_count, adjustment_count;
    /* The pieces in order: read the records through the litryn_margin_protrusion_*_at accessors,
     * which read the arrays below where they are set. */
    const litryn_margin_protrusion_piece *pieces;
    size_t piece_count;
    /* The records as one array each when this result holds them all as numbered here, else NULL
     * (an opportunity is then read through the result's own accessor, which reads its key again).
     */
    const litryn_margin_protrusion_line *lines;
    const litryn_margin_protrusion_opportunity *opportunities;
    const litryn_margin_protrusion_adjustment *adjustments;
} litryn_margin_protrusion_view;

/* The piece holding the view's record i of a kind; i is in range. The last piece starting at or
 * before i holds it: an empty piece starts where the next one does. */
static inline const litryn_margin_protrusion_piece *
litryn_margin_protrusion_seek(const litryn_margin_protrusion_view *v, unsigned kind, size_t i)
{
    const litryn_margin_protrusion_piece *p = v->pieces;
    size_t lo = 0;
    size_t hi = v->piece_count;
    while (hi - lo > 1)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p[mid].start[kind] <= i)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    return &p[lo];
}

/* Line i numbered as the view numbers it. */
static inline litryn_margin_protrusion_line
litryn_margin_protrusion_line_at(const litryn_margin_protrusion_view *v, size_t i)
{
    if (v->lines)
    {
        return v->lines[i];
    }
    const litryn_margin_protrusion_piece *p =
        litryn_margin_protrusion_seek(v, LITRYN_MARGIN_PROTRUSION_LINES, i);
    litryn_margin_protrusion_line l = p->lines[p->at[LITRYN_MARGIN_PROTRUSION_LINES] + i -
                                               p->start[LITRYN_MARGIN_PROTRUSION_LINES]];
    l.input_line += p->move[LITRYN_MARGIN_PROTRUSION_LINES];
    l.left_cluster = l.has_left ? l.left_cluster + p->clusters : SIZE_MAX;
    l.right_cluster = l.has_right ? l.right_cluster + p->clusters : SIZE_MAX;
    l.first_opportunity += p->move[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES];
    l.first_adjustment += p->move[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS];
    return l;
}

static inline litryn_margin_protrusion_adjustment
litryn_margin_protrusion_adjustment_at(const litryn_margin_protrusion_view *v, size_t i)
{
    if (v->adjustments)
    {
        return v->adjustments[i];
    }
    const litryn_margin_protrusion_piece *p =
        litryn_margin_protrusion_seek(v, LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS, i);
    litryn_margin_protrusion_adjustment a =
        p->adjustments[p->at[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS] + i -
                       p->start[LITRYN_MARGIN_PROTRUSION_ADJUSTMENTS]];
    a.line += p->move[LITRYN_MARGIN_PROTRUSION_LINES];
    a.opportunity += p->move[LITRYN_MARGIN_PROTRUSION_OPPORTUNITIES];
    a.cluster += p->clusters;
    return a;
}

/* Owns three dense derived vectors and a reference to each result its pieces read; borrows
 * tracking and its immutable lower chain through destruction, and a result it shares records
 * with reads only those records, so its own borrowed chain may be gone. Operational errors preserve
 * *out; semantic refusal publishes NULL. Every nonempty physical line, including
 * forced/final/display-only, is eligible. Logical advance and glyph geometry never change. Optical
 * advance is a fitting descriptor, never the advance for subsequent inline/block geometry. No
 * positioning. */
litryn_result litryn_margin_protrusion_build(litryn_allocator,
                                             const litryn_margin_protrusion_request *,
                                             litryn_margin_protrusion_report *);
/* A result is reference counted: destroy removes a holder and frees the last. */
void litryn_margin_protrusion_destroy(litryn_margin_protrusion_result *);
litryn_result litryn_margin_protrusion_get(const litryn_margin_protrusion_result *,
                                           litryn_margin_protrusion_view *);
/* Whether two results hold the same lines, opportunities and adjustments as their views number
 * them: the oracle for one that took lines from the result before it. */
bool litryn_margin_protrusion_equal(const litryn_margin_protrusion_result *,
                                    const litryn_margin_protrusion_result *);
#endif
