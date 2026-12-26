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
    /* A command gives the text its format and holds more than it, and is not parted there. */
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE,
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY,
    /* A neighbour the edit would stand beside holds a problem: an unfinished form or an error
     * (LANGUAGE "Problems and their stand-ins"), which only Source can mend. */
    LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROBLEM
} litryn_authored_edit_capability;

/* Closed set of authored inline wrappers; no property/style resolution. */
typedef enum litryn_authored_wrapper_kind
{
    LITRYN_AUTHORED_WRAPPER_STRONG = 0,
    LITRYN_AUTHORED_WRAPPER_EMPHASIS,
    LITRYN_AUTHORED_WRAPPER_STRIKE,
    LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT, /* `^{…}`, LANGUAGE §12. */
    LITRYN_AUTHORED_WRAPPER_SUBSCRIPT,   /* `_{…}`. */
    LITRYN_AUTHORED_WRAPPER_UNDERLINE    /* `\\underline{…}`, LANGUAGE "Prose and formatting". */
} litryn_authored_wrapper_kind;

typedef enum litryn_authored_edit_wrapper_state
{
    LITRYN_AUTHORED_EDIT_WRAPPER_OFF = 0,
    LITRYN_AUTHORED_EDIT_WRAPPER_ON
} litryn_authored_edit_wrapper_state;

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
} litryn_authored_edit_measurement;

typedef struct litryn_authored_text_edit_plan litryn_authored_text_edit_plan;

/* One edit of a batch in the making, as the checks the planners share read it. */
typedef struct litryn_authored_plan_edit
{
    size_t start, delete_length;
    const unsigned char *insert;
    size_t insert_length;
} litryn_authored_plan_edit;

/* Raw byte batches handed to the finalizer without semantic admission or operation proof. */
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

/* Test hook: a batch's plan, as no production command makes one (commands use their owning
 * planners, and plan construction is private to them). */
litryn_result litryn_authored_text_edit_plan_test_batch(
    litryn_allocator allocator, const litryn_authored_edit_test_batch *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

void litryn_authored_text_edit_plan_destroy(litryn_authored_text_edit_plan *plan);

size_t litryn_authored_text_edit_plan_edit_count(const litryn_authored_text_edit_plan *plan);
litryn_result litryn_authored_text_edit_plan_edit(const litryn_authored_text_edit_plan *plan,
                                                  size_t index, litryn_source_edit *out_edit);
litryn_result litryn_authored_text_edit_plan_footprint(const litryn_authored_text_edit_plan *plan,
                                                       size_t *out_start, size_t *out_length);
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
