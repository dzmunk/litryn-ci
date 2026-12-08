#ifndef LITRYN_AUTHORED_PRESENTATION_H
#define LITRYN_AUTHORED_PRESENTATION_H

#include "authored_plan.h"
#include "authored_update.h"

typedef enum litryn_authored_presentation_disposition
{
    LITRYN_AUTHORED_PRESENTATION_CERTIFIED,
    LITRYN_AUTHORED_PRESENTATION_NOT_CERTIFIED
} litryn_authored_presentation_disposition;

typedef enum litryn_authored_presentation_reason
{
    LITRYN_AUTHORED_PRESENTATION_NONE,
    LITRYN_AUTHORED_PRESENTATION_COMMAND,
    LITRYN_AUTHORED_PRESENTATION_AUTHORED_FALLBACK,
    LITRYN_AUTHORED_PRESENTATION_BODY,
    LITRYN_AUTHORED_PRESENTATION_REGION,
    LITRYN_AUTHORED_PRESENTATION_TRANSITION,
    LITRYN_AUTHORED_PRESENTATION_PLACEMENT
} litryn_authored_presentation_reason;

typedef struct litryn_authored_presentation_measurement
{
    litryn_authored_presentation_disposition disposition;
    litryn_authored_presentation_reason reason;
    size_t owner_queries, locator_queries, allocation_calls, allocated_bytes;
    size_t body_queries;
    size_t payload_bytes_inspected, payload_spans_visited;
} litryn_authored_presentation_measurement;

typedef struct litryn_authored_presentation_certificate litryn_authored_presentation_certificate;

typedef enum litryn_authored_presentation_operation
{
    LITRYN_AUTHORED_PRESENTATION_INSERT_LITERAL,
    LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_BREAK,
    LITRYN_AUTHORED_PRESENTATION_DELETE,
    LITRYN_AUTHORED_PRESENTATION_SET_WRAPPER,
    LITRYN_AUTHORED_PRESENTATION_REPLACE_LITERAL,
    LITRYN_AUTHORED_PRESENTATION_PARAGRAPH_REGION
} litryn_authored_presentation_operation;

typedef struct litryn_authored_presentation_owner
{
    litryn_authored_handle owner;
    litryn_authored_locator locator;
    litryn_authored_origin envelope;
    size_t gap;
} litryn_authored_presentation_owner;

typedef struct litryn_authored_presentation_facts
{
    litryn_authored_source_entry old_source, new_source;
    const litryn_source *source_identity; /* Source operation association token only. */
    litryn_u32 contract;
    litryn_u64 old_publication, new_publication;
    /* One emitted change, or a wrapper's combined placement envelope. Its
     * actual two-change correspondence is retained separately below. */
    litryn_text_change change;
    litryn_authored_wrapper_proof wrapper;
    litryn_authored_replacement_proof replacement_proof;
    /* Whole root Content, including non-rendering configuration. Owner gaps
     * use this base, not file zero. Edits are separately bounded by its interior. */

    litryn_authored_origin old_body, new_body;
    litryn_authored_presentation_operation operation;
    litryn_authored_paragraph_break_route route;
    size_t owner_index, owner_count, old_count, new_count;
    litryn_authored_handle old_owner;
    litryn_authored_locator old_locator;
    litryn_authored_origin old_envelope;
    size_t old_gap, old_suffix_gap, new_suffix_gap;
    litryn_authored_presentation_owner second_old;
    litryn_authored_handle old_body_owner, new_body_owner;
    /* Trailing fields are exact when there is no suffix. Otherwise the certified
     * unchanged suffix and one-step source delta preserve the old trailing gap. */
    size_t old_trailing_gap, new_trailing_gap;
    bool has_suffix;
    litryn_authored_presentation_owner replacement[2];
} litryn_authored_presentation_facts;

/* Independent bounded slot/complement validation; no profile projector. */
bool litryn_authored_presentation_region_valid(const litryn_authored_result *old_result,
                                               const litryn_authored_result *new_result,
                                               const litryn_authored_presentation_facts *facts,
                                               size_t *out_queries);

/* Only after this exact plan successfully publishes. Captures the publisher's
 * normalized bounded owner-sequence replacement and immutable-complement proof. The owned
 * certificate borrows ONLY its exact result pair through certificate destruction;
 * it copies transition/publication/placement records and source/CST identity
 * tokens (never dereferenced). It borrows no source/CST storage, sidecar, plan,
 * evidence or view. NOT_CERTIFIED leaves out_certificate unchanged;
 * operational errors leave both outputs unchanged. */
litryn_result litryn_authored_update_plan_certify_presentation(
    const litryn_authored_update_plan *plan, const litryn_authored_text_edit_plan *edit_plan,
    litryn_authored_presentation_certificate **out_certificate,
    litryn_authored_presentation_measurement *out_measurement);
void litryn_authored_presentation_certificate_destroy(
    litryn_authored_presentation_certificate *certificate);
litryn_result litryn_authored_presentation_certificate_read(
    const litryn_authored_presentation_certificate *certificate,
    const litryn_authored_result *old_result, const litryn_authored_result *new_result,
    litryn_source_id source_id, litryn_authored_presentation_facts *out_facts);

litryn_result
litryn_authored_presentation_test_region(litryn_authored_presentation_certificate *certificate,
                                         size_t field);

/* Deliberate private certificate corruption control, outside normal publication. */
litryn_result
litryn_authored_presentation_test_gap(litryn_authored_presentation_certificate *certificate,
                                      bool restore);
litryn_result
litryn_authored_presentation_test_body(litryn_authored_presentation_certificate *certificate,
                                       bool restore);

litryn_result
litryn_authored_presentation_test_wrapper(litryn_authored_presentation_certificate *certificate,
                                          size_t field);

litryn_result
litryn_authored_presentation_test_replacement(litryn_authored_presentation_certificate *certificate,
                                              size_t field);

/* Toggle one deletion certificate's structural fact for fail-closed tests. */
litryn_result
litryn_authored_presentation_test_deletion(litryn_authored_presentation_certificate *certificate,
                                           size_t field);

/* Atomic pair/certificate staging. NOT_CERTIFIED publishes a valid pair and a
 * NULL certificate; operational failure leaves every output unchanged. */
litryn_result litryn_authored_update_with_presentation(
    const litryn_authored_result *old_result, const litryn_authored_sidecar *old_sidecar,
    const litryn_source *source, const litryn_syntax_tree *syntax, litryn_source_id source_id,
    const litryn_text_transition *transition, const litryn_syntax_evidence *evidence,
    const litryn_authored_text_edit_plan *edit_plan, litryn_authored_result **out_result,
    litryn_authored_sidecar **out_sidecar,
    litryn_authored_presentation_certificate **out_certificate,
    litryn_authored_update_measurement *out_update,
    litryn_authored_presentation_measurement *out_presentation);

#endif
