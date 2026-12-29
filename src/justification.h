#ifndef LITRYN_JUSTIFICATION_H
#define LITRYN_JUSTIFICATION_H
#include "line_compose.h"
#include "line_records.h"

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
    const litryn_typesetting_result *typesetting; /* Immutable typography authority. */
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
    const litryn_typesetting_result *typesetting;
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
 * The optimizer checks selected unsuppressed capacities individually under reuse_verify.
 * Ordinary final justification always validates selected suppressed states. */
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

/* Each paragraph taken from paragraph q of the earlier composition keeps its segment, when its
 * settings, line count and cluster and fragment presence match. The request's policies must be the
 * earlier build's, and with `settings` a taken paragraph's own what the earlier one's were (the
 * caller's promise, as for the composition copy). */
typedef struct litryn_justification_reuse
{
    const struct litryn_justification_result *previous;
    const litryn_line_compose_take *takes;
    size_t take_count;
} litryn_justification_reuse;

/* How a paragraph's lines are set. */
typedef struct litryn_justification_settings
{
    /* Explicit logical-start alignment: suppression and optical start fitting remain active, but
     * no line stretches or shrinks, and no capacity is asked for. */
    bool start_aligned;
    /* `full-justify` (LANGUAGE §6): a nonempty last or forced line of a justified paragraph is
     * justified too. */
    bool justify_last;
    bool fitting; /* Whether the request's optical fitting is asked for its lines. */
} litryn_justification_settings;

/* Paragraph i's own: the same for equal inputs. */
typedef litryn_justification_settings (*litryn_justification_settings_fn)(void *, size_t i);

typedef struct litryn_justification_request
{
    const litryn_line_compose_result *composition;
    litryn_spacing_policy_fn policy; /* NULL: zero capacity, suppression still applies. */
    void *policy_user;
    litryn_optical_fitting_fn fitting; /* NULL preserves every legacy target. */
    void *fitting_user;
    /* Every paragraph's (litryn_justification_settings), a start-aligned one's without a policy;
     * or with `settings` none's, each paragraph's own being asked for. */
    bool start_aligned, justify_last;
    litryn_justification_settings_fn settings;
    void *settings_user;
    const litryn_justification_reuse *reuse; /* Optional. */
    /* Optional, by composed line: the part of a justified line's adjustment that glyph scaling
     * takes before word spacing (TEXT_COMPOSITION "Justification ranges"), signed as the
     * adjustment; word spacing takes what remains, within its capacity, and leaves the rest as
     * the line's residual. A synchronous read of the selected scores, zero for a line
     * without a share. A kept line does not need its score read again. */
    litryn_layout_unit (*scaled_first)(void *, size_t line);
    void *scaled_user;
    /* Where the composition opens inside a paragraph (a candidate line's), its first line's number
     * there (litryn_optical_fitting_request.line_in_paragraph); zero otherwise. */
    size_t first_line_in_paragraph;
    /* Store new records in a shared chunk. Reusing an earlier result implies this. */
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
    size_t shared_ranges,
        shared_lines;       /* Whole segment ranges taken without reading their interiors. */
    size_t certified_lines; /* Lines whose segment bases follow a composition patch. */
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

typedef struct litryn_justification_view
{
    const litryn_line_compose_result *composition;
    size_t line_count, opportunity_count, adjustment_count;
    const litryn_line_directory *directory;
    size_t segment_count;
    /* Contiguous arrays for a fresh build without keep or reuse. Otherwise NULL. */
    const litryn_justification_line *lines;
    const litryn_spacing_opportunity *opportunities;
    const litryn_spacing_adjustment *adjustments;
} litryn_justification_view;

/* All three streams share a last-read paragraph. Zero-initialize and set view. */
typedef struct litryn_justification_reader
{
    const litryn_justification_view *view;
    litryn_line_record_reader records;
} litryn_justification_reader;

static inline litryn_justification_line litryn_justification_line_at(litryn_justification_reader *r,
                                                                     size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 0, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_line - (p ? p->line : 0);
    const litryn_justification_line *records = s->lines;
    litryn_justification_line l = records[k];
    l.input_line += s->line_delta + (p ? p->line : 0);
    l.first_opportunity += s->opportunity_delta + (p ? p->opportunity : 0);
    l.first_adjustment += s->adjustment_delta + (p ? p->adjustment : 0);
    return l;
}

static inline litryn_spacing_opportunity
litryn_justification_opportunity_at(litryn_justification_reader *r, size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 1, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_opportunity - (p ? p->opportunity : 0);
    const litryn_spacing_opportunity *records = s->opportunities;
    litryn_spacing_opportunity o = records[k];
    o.line += s->line_delta + (p ? p->line : 0);
    o.cluster =
        o.cluster == SIZE_MAX ? SIZE_MAX : o.cluster + s->cluster_delta + (p ? p->cluster : 0);
    return o;
}

static inline litryn_spacing_adjustment
litryn_justification_adjustment_at(litryn_justification_reader *r, size_t i)
{
    const litryn_line_segment *s = litryn_line_record_seek(r->view->directory, &r->records, 2, i);
    const litryn_line_piece *p = r->records.piece;
    const size_t k = i - s->first_adjustment - (p ? p->adjustment : 0);
    const litryn_spacing_adjustment *records = s->adjustments;
    litryn_spacing_adjustment a = records[k];
    a.line += s->line_delta + (p ? p->line : 0);
    a.cluster =
        a.cluster == SIZE_MAX ? SIZE_MAX : a.cluster + s->cluster_delta + (p ? p->cluster : 0);
    a.opportunity = a.opportunity == SIZE_MAX
                        ? SIZE_MAX
                        : a.opportunity + s->opportunity_delta + (p ? p->opportunity : 0);
    a.measurement_fragment =
        a.measurement_fragment == SIZE_MAX
            ? SIZE_MAX
            : a.measurement_fragment + s->fragment_delta + (p ? p->fragment : 0);
    return a;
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
/* Find a kept paragraph and its ordinal among the paragraphs with lines. */
bool litryn_justification_paragraph(const litryn_justification_result *, size_t paragraph,
                                    size_t *ordinal, litryn_line_segment *out);
/* How many of the result's lines it keeps from an earlier result. */
size_t litryn_justification_kept_lines(const litryn_justification_result *);
/* The word spaces its justified lines moved: summed over the retained ranges. */
size_t litryn_justification_adjusted_spaces(const litryn_justification_result *);
/* Whether every segment of the result is in a shared chunk (it was built with keep). */
bool litryn_justification_keepable(const litryn_justification_result *);
/* Whether the result's records are allocated by this allocator (and so may outlive what owns
 * another). */
bool litryn_justification_allocated_by(const litryn_justification_result *, litryn_allocator);
/* A store holds the immutable result beside its input. Drop with litryn_justification_destroy. */
void litryn_justification_retain(litryn_justification_result *);
/* Whether two results hold equal records, read by number: the check of a kept result. */
bool litryn_justification_equal(const litryn_justification_result *,
                                const litryn_justification_result *);
#endif
