#ifndef LITRYN_LINE_COMPOSE_INTERNAL_H
#define LITRYN_LINE_COMPOSE_INTERNAL_H
#include "discretionary_certificate.h"
#include "line_compose.h"
#include "shaped_fragment.h"
/* Composition owner and optimizer only. Candidate views expire at next evaluate.
 * Incoming prefixes are immutable borrowed values. Outgoing prefixes are owned;
 * exact equality compares all future-relevant right-side data, never pointers. */
typedef struct litryn_compose_evaluator litryn_compose_evaluator;
typedef struct litryn_compose_prefix litryn_compose_prefix;

typedef struct litryn_compose_evaluation
{
    litryn_line_compose_report report;
    litryn_line_compose_view view;
    litryn_compose_prefix *prefix;
} litryn_compose_evaluation;

typedef enum litryn_compose_prefix_origin
{
    LITRYN_COMPOSE_PREFIX_RECONSTRUCTION = 0,
    LITRYN_COMPOSE_PREFIX_EXACT_DISCRETIONARY,
    LITRYN_COMPOSE_PREFIX_PREPARED_DISCRETIONARY
} litryn_compose_prefix_origin;

/* Cached once at creation. The separate ORIGINAL identity proof can admit other
 * prefixes without changing these origin/floor facts or future value equality. */
typedef struct litryn_compose_prefix_facts
{
    litryn_compose_prefix_origin origin;
    size_t paragraph, logical_start, logical_end, run_count, cluster_count;
    litryn_layout_unit natural_advance;
    /* Its last measurement group, measured with the original text after it (litryn_flow_join). */
    litryn_flow_join tail;
    litryn_fixed_tracking_span tracking; /* Not in natural_advance (LANGUAGE §6). */
    bool suffix_safe, visible, spacing, bidi, topology, compact;
} litryn_compose_prefix_facts;

/* Optional within-owner ORIGINAL request/geometry identity cache. Visits charge
 * compared bytes, clusters, glyphs and scalar levels; no callback or allocation. */
void litryn_compose_prefix_original(litryn_compose_evaluator *, litryn_compose_prefix *, bool *,
                                    size_t *);

void litryn_compose_prefix_get_facts(const litryn_compose_prefix *, litryn_compose_prefix_facts *);

/* Exact selected composition request. Incoming is kept separately even for a
 * zero-logical-length insertion, whose higher-floor certificate is still required. */
typedef struct litryn_compose_prepared_use
{
    bool incoming_prefix, has_left_splice_floor;
    size_t left_splice_floor;
} litryn_compose_prepared_use;

litryn_result litryn_compose_evaluator_create(litryn_allocator allocator,
                                              const litryn_line_compose_request *request,
                                              litryn_compose_evaluator **out);
void litryn_compose_evaluator_destroy(litryn_compose_evaluator *engine);
/* The evaluator's own measurement of the input at `measure`, or NULL at another measure: a caller
 * indexing the same input may borrow it until the evaluator is destroyed. */
struct litryn_flow_engine *litryn_compose_evaluator_flow(litryn_compose_evaluator *,
                                                         litryn_layout_unit measure);
/* The clusters whose letter spacing it has indexed. */
size_t litryn_compose_evaluator_spaced(const litryn_compose_evaluator *);
/* The selected record carries the first measure. A terminal forced or
 * display-only continuation uses continuation_measure (zero: request default).
 * Negative measures refuse; no lower input or retained prefix is changed. */
litryn_result litryn_compose_evaluate(litryn_compose_evaluator *engine,
                                      const litryn_line_plan_line *line,
                                      const litryn_compose_prefix *prefix,
                                      litryn_layout_unit continuation_measure,
                                      litryn_compose_evaluation *out);
litryn_result litryn_compose_prefix_retain(litryn_compose_prefix *prefix);
void litryn_compose_prefix_destroy(litryn_compose_prefix *prefix);
bool litryn_compose_prefix_equal(const litryn_compose_prefix *a, const litryn_compose_prefix *b);
size_t litryn_compose_prefix_end(const litryn_compose_prefix *prefix);
litryn_result litryn_compose_build_internal(litryn_allocator allocator,
                                            const litryn_line_compose_request *request,
                                            const litryn_line_plan *plan,
                                            litryn_line_compose_report *out);

/* Operation-local canonical patch pair. Owns copied transform and a ref-counted
 * prefix owner; states share its immutable RIGHT value. No full candidate line. */
typedef struct litryn_compose_prepared_boundary litryn_compose_prepared_boundary;

typedef struct litryn_compose_prepared_facts
{
    litryn_line_plan_line candidate;
    /* left_floor: how far back the LEFT patch's shaping may read, unless its line starts later: to
     * its run's start, or that of a run that a margin note joins to it. */
    size_t left_start, left_end, right_end, left_floor;
    litryn_layout_unit left_advance, left_suppression;
    /* The LEFT patch's first measurement group, measured with the original text before it; and
     * that group less the suppressed spaces ending its line (left_suppression), as the line's
     * effective width measures it. */
    litryn_flow_join left_head, left_head_retained;
    litryn_fixed_tracking_span left_tracking; /* Not in left_advance (LANGUAGE §6). */
    bool reconstruction;
    bool unavailable, empty, spacing, certified, bounded_floor_valid;
    bool prefix_safe, suffix_safe;
} litryn_compose_prepared_facts;

typedef struct litryn_compose_preparation
{
    litryn_discretionary_certification certificate;
    litryn_line_discretionary_outcome outcome;
    litryn_line_discretionary_work work;
    litryn_line_reconstruct_work reconstruction_work;
    bool certificate_called, attempted;
    litryn_compose_prepared_boundary *boundary;
} litryn_compose_preparation;

litryn_result litryn_compose_prepare(litryn_compose_evaluator *, const litryn_line_plan_line *,
                                     litryn_discretionary_intrinsic_policy_fn, void *,
                                     litryn_compose_preparation *);
litryn_result litryn_compose_prepare_reconstruction(litryn_compose_evaluator *,
                                                    const litryn_line_plan_line *,
                                                    litryn_compose_preparation *);
void litryn_compose_prepared_destroy(litryn_compose_prepared_boundary *);
void litryn_compose_prepared_get(const litryn_compose_prepared_boundary *,
                                 litryn_compose_prepared_facts *);
/* The bytes [*start, *end) whose text the break sets anew, before it and after. */
void litryn_compose_prepared_reads(const litryn_compose_prepared_boundary *, size_t *start,
                                   size_t *end);
litryn_result litryn_compose_prepared_prefix(const litryn_compose_prepared_boundary *,
                                             litryn_compose_prefix **);
/* Shared admission/BOT/floor/candidate proof, without shaping or callbacks. */
litryn_result litryn_compose_prepared_can_reuse(litryn_compose_evaluator *,
                                                const litryn_compose_prepared_boundary *,
                                                const litryn_line_plan_line *,
                                                litryn_compose_prepared_use, bool *);
litryn_result
litryn_compose_prepared_verify(litryn_compose_evaluator *, const litryn_compose_prepared_boundary *,
                               const litryn_line_plan_line *, litryn_compose_prepared_use,
                               litryn_line_discretionary_policy_fn, void *, bool *matches);
/* A patch's measurement fragments, both its sides', made once and only where they are asked for:
 * glyph scaling and certified vertical metrics read them. None are there before. Returned slices
 * borrow the immutable patch owner; no per-edge glyph scan. */
litryn_result litryn_compose_prepared_measure(litryn_compose_evaluator *,
                                              litryn_compose_prepared_boundary *);
litryn_result litryn_compose_prefix_measure(litryn_compose_evaluator *, litryn_compose_prefix *);
void litryn_compose_prepared_fragments(const litryn_compose_prepared_boundary *,
                                       const litryn_shaped_fragment **, size_t *);
void litryn_compose_prefix_fragments(const litryn_compose_prefix *, const litryn_shaped_fragment **,
                                     size_t *);

typedef struct litryn_compose_cluster_view
{
    /* Proved physical LEFT-to-RIGHT order: suppressed spaces last, or first at an odd level. */
    const litryn_shaped_cluster *clusters;
    size_t count, cache_index; /* Operation-local caller slot, not value identity. */
    size_t glyph_count, suppressed_count;
    bool valid, nonbacktracking; /* Every individual glyph, including suppressed material. */
} litryn_compose_cluster_view;

/* Lazy neutral geometry cache only on explicit request. Slots identify the two
 * caller-owned side summaries; neither slots nor caches enter prefix equality. */
litryn_result litryn_compose_prepared_index_clusters(litryn_compose_prepared_boundary *, size_t);
void litryn_compose_prepared_clusters(const litryn_compose_prepared_boundary *,
                                      litryn_compose_cluster_view *);
void litryn_compose_prefix_clusters(const litryn_compose_prefix *, litryn_compose_cluster_view *);
#endif
