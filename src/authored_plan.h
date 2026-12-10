#ifndef LITRYN_AUTHORED_PLAN_H
#define LITRYN_AUTHORED_PLAN_H

#include "authored_selection.h"
#include "litryn/authored.h"
#include "litryn/change.h"

/* Owned atomic source transactions and publication evidence. Semantic admission
 * belongs to the operation planners in authored_edit.h. */
typedef enum litryn_authored_edit_disposition
{
    LITRYN_AUTHORED_EDIT_PREPARED,
    LITRYN_AUTHORED_EDIT_NOOP,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED
} litryn_authored_edit_disposition;

typedef enum litryn_authored_edit_capability
{
    LITRYN_AUTHORED_EDIT_CAPABLE = 0,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_SIDE,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_WORD_SELECTION,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY
} litryn_authored_edit_capability;

/* Closed set of authored inline wrappers; no property/style resolution. */
typedef enum litryn_authored_wrapper_kind
{
    LITRYN_AUTHORED_WRAPPER_STRONG = 0,
    LITRYN_AUTHORED_WRAPPER_EMPHASIS,
    LITRYN_AUTHORED_WRAPPER_STRIKE,
    LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT, /* `^{…}`, LANGUAGE_12 §12. */
    LITRYN_AUTHORED_WRAPPER_SUBSCRIPT    /* `_{…}`. */
} litryn_authored_wrapper_kind;

typedef enum litryn_authored_edit_wrapper_state
{
    LITRYN_AUTHORED_EDIT_WRAPPER_OFF = 0,
    LITRYN_AUTHORED_EDIT_WRAPPER_ON
} litryn_authored_edit_wrapper_state;

typedef enum litryn_authored_edit_join_separator
{
    LITRYN_AUTHORED_EDIT_JOIN_NONE = 0,
    LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE
} litryn_authored_edit_join_separator;

typedef enum litryn_authored_paragraph_break_route
{
    LITRYN_AUTHORED_PARAGRAPH_BREAK_NONE = 0,
    LITRYN_AUTHORED_PARAGRAPH_BREAK_START,
    LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE,
    LITRYN_AUTHORED_PARAGRAPH_BREAK_END
} litryn_authored_paragraph_break_route;

typedef struct litryn_authored_edit_measurement
{
    size_t text_fragments_inspected;
    size_t authored_records_inspected;
    size_t context_bytes_inspected;
    size_t syntax_records_inspected;
    size_t replacement_bytes_inspected;
    /* Final encoded suffix plus immediate retained-source lookahead. */
    size_t generated_boundary_bytes_inspected;
    /* Subset of source/context work proving retained forced-line result coverage. */
    size_t result_boundary_bytes_inspected;
    size_t result_boundary_fragments_inspected;
    size_t source_bytes_copied;
    /* Source bytes submitted to exact no-op comparison; not inspection copies. */
    size_t source_bytes_compared;
    size_t emitted_edit_count;
    size_t emitted_insert_bytes;
    size_t allocation_calls;
    size_t allocated_bytes;
    size_t formatting_body_owners, formatting_paragraphs;
    /* Source-plan interval only; never presentation evidence. */
    size_t document_first_owner, document_old_owners, document_new_owners;
    size_t profile_contexts_inspected;
    size_t profile_events_inspected;
    size_t profile_allocation_calls;
    size_t profile_allocated_bytes;
    litryn_authored_paragraph_break_route paragraph_break_route;
} litryn_authored_edit_measurement;

typedef struct litryn_authored_text_edit_plan litryn_authored_text_edit_plan;

/* Private finalizer test seam: raw byte batches without semantic admission or
 * operation proof. Production commands must use their owning planners. */
typedef struct litryn_authored_edit_test_batch
{
    const litryn_source *source;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    const litryn_source_edit *edits;
    size_t edit_count;
    size_t footprint_start, footprint_end;
    litryn_authored_edit_selection post;
    litryn_authored_selection_role roles[2];
} litryn_authored_edit_test_batch;

litryn_result litryn_authored_text_edit_plan_test_batch(
    litryn_allocator allocator, const litryn_authored_edit_test_batch *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

/* Private operation evidence, set only by validated collapsed ordinary Text insertion. No spelling
 * inference; result is a comparison token. Used only while the exact source/result/transition are
 * alive. */
litryn_result litryn_authored_text_edit_plan_literal_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_literal);

/* Finalized semantic deletion: authentic collapsed discovery or checked range
 * validation, followed by complete survivor validation, share this proof. It
 * proves actual committed bytes and finalized post-selection, not cluster count
 * or source shrinkage. Fixed-format/HardBreak content uses the same structural
 * proof once its complete semantic source stage succeeds.
 * Generic replacement is never marked. Borrows
 * the live original result/source association. Compares emitted payload against
 * current source without copying it. Missing proof publishes false/zero outputs;
 * operational errors preserve all outputs. No Unicode state is retained. */
litryn_result litryn_authored_text_edit_plan_deletion_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_deletion,
    litryn_authored_handle *out_owner, size_t *out_payload_bytes, size_t *out_payload_spans);

/* Finalized ordinary single-run literal replacement. Payload remains owned once by
 * the edit plan; certification compares every committed byte before copying these
 * compact facts. No certificate borrows the plan or its payload. */
typedef struct litryn_authored_replacement_proof
{
    const litryn_syntax_tree *syntax_identity;
    litryn_u64 publication;
    litryn_authored_handle text, body;

    litryn_authored_origin paragraph, body_origin, literal;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_post_selection post;
    litryn_text_change change;
    size_t fragment_index;
    size_t retained_prefix, retained_suffix;
    size_t inserted_prefix, inserted_replacement;
} litryn_authored_replacement_proof;

bool litryn_authored_replacement_proof_valid(const litryn_authored_replacement_proof *proof,
                                             litryn_authored_source_entry old_source,
                                             litryn_authored_source_entry new_source);
litryn_result litryn_authored_text_edit_plan_replacement_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_replacement_proof *out_proof, size_t *out_bytes, size_t *out_spans);

/* Bounded formatting transaction, issued only by the restricted known-wrapper planner.
 * The envelope is placement metadata, never a replacement source edit. Payload
 * bytes and both changes are copied; no pointer borrows planner storage. */
typedef struct litryn_authored_wrapper_proof
{
    const litryn_syntax_tree *syntax_identity;
    litryn_u64 publication;
    litryn_authored_handle text;
    litryn_authored_origin paragraph;
    litryn_authored_edit_wrapper_state state;
    litryn_authored_wrapper_kind kind;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_post_selection post;
    litryn_text_change changes[2], envelope;
    size_t payload_length;
    unsigned char payload[10];
    /* Exact planner-validated opening, copied before source commit. */
    unsigned char opening[8];
} litryn_authored_wrapper_proof;

bool litryn_authored_wrapper_proof_valid(const litryn_authored_wrapper_proof *proof,
                                         litryn_authored_source_entry old_source,
                                         litryn_authored_source_entry new_source);

litryn_result litryn_authored_text_edit_plan_wrapper_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_wrapper_proof *out_proof, size_t *out_bytes, size_t *out_spans);

/* Candidate bounded Paragraph topology, independent of command and post-target.
 * Counts admit only 1->1, 1->2 and 2->1. The publisher must prove the exact
 * canonical body region and complement; these handles alone authorize nothing. */
typedef struct litryn_authored_paragraph_region
{
    const litryn_syntax_tree *syntax_identity;
    litryn_u64 publication;
    litryn_authored_handle owners[2];
    size_t old_count, new_count;
    litryn_text_change envelope;
} litryn_authored_paragraph_region;

litryn_result litryn_authored_text_edit_plan_region_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition, bool *out_present,
    litryn_authored_paragraph_region *out_region, size_t *out_bytes, size_t *out_spans);

/* Toggle candidate evidence only; finalized source semantics remain untouched. */
litryn_result litryn_authored_text_edit_plan_test_region(litryn_authored_text_edit_plan *plan,
                                                         size_t field);

/* Deliberate private finalization corruption control, never used by commands. */
litryn_result
litryn_authored_text_edit_plan_test_deletion_finalization(litryn_authored_text_edit_plan *plan,
                                                          bool corrupt);

/* Only finalized ordinary MIDDLE ParagraphBreak router plans carry this proof;
 * direct split plans do not. Optional counters measure committed
 * payload verification (zero before source application). */
litryn_result litryn_authored_text_edit_plan_paragraph_break_proof(
    const litryn_authored_text_edit_plan *plan, const litryn_authored_result *result,
    const litryn_source *source, const litryn_text_transition *transition,
    litryn_authored_paragraph_break_route *out_route, litryn_authored_handle *out_paragraph,
    size_t *out_payload_bytes, size_t *out_payload_spans);

/* Deliberate private route/finalization corruption control, never used by commands. */
litryn_result
litryn_authored_text_edit_plan_test_break_facts(litryn_authored_text_edit_plan *plan,
                                                litryn_authored_paragraph_break_route route,
                                                size_t post_length);

void litryn_authored_text_edit_plan_destroy(litryn_authored_text_edit_plan *plan);

litryn_authored_edit_disposition
litryn_authored_text_edit_plan_disposition(const litryn_authored_text_edit_plan *plan);
size_t litryn_authored_text_edit_plan_edit_count(const litryn_authored_text_edit_plan *plan);
litryn_result litryn_authored_text_edit_plan_edit(const litryn_authored_text_edit_plan *plan,
                                                  size_t index, litryn_source_edit *out_edit);
litryn_result litryn_authored_text_edit_plan_transition(const litryn_authored_text_edit_plan *plan,
                                                        litryn_text_transition *out_transition);
litryn_result litryn_authored_text_edit_plan_footprint(const litryn_authored_text_edit_plan *plan,
                                                       size_t *out_start, size_t *out_length);
litryn_result litryn_authored_text_edit_plan_caret(const litryn_authored_text_edit_plan *plan,
                                                   litryn_authored_edit_caret *out_caret);
litryn_result
litryn_authored_text_edit_plan_post_selection(const litryn_authored_text_edit_plan *plan,
                                              litryn_authored_edit_post_selection *out_selection);
litryn_authored_edit_measurement
litryn_authored_text_edit_plan_measurement(const litryn_authored_text_edit_plan *plan);

/* Whether ordered, nonoverlapping edits would change whether retained text opens a
 * line-prefix comment, or would insert a line-prefix comment opener. Structural
 * planners that emit raw edits check this before commitment; plan construction
 * applies it to every authored text plan. Source-mode input is not checked. */
litryn_result litryn_source_comment_prefix_hazard(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_source_edit *edits, size_t count,
                                                  bool *out);

/* Rechecks exact source-object, revision, and length association, then applies
 * one ordinary source transaction. Failure preserves source and plan. */
litryn_result litryn_authored_text_edit_plan_apply(const litryn_authored_text_edit_plan *plan,
                                                   litryn_source *source, bool *out_changed);

#endif
