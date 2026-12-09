#ifndef LITRYN_CONTENT_REALIZE_H
#define LITRYN_CONTENT_REALIZE_H
#include "content_value.h"
#include "publishing.h"
#include "text_itemize.h"

typedef struct litryn_content_realization litryn_content_realization;
typedef struct litryn_content_assembly litryn_content_assembly;

typedef struct litryn_content_realize_limits
{
    size_t visits, inspected_bytes, records, logical_bytes, depth, storage_bytes, persistent_empty;
} litryn_content_realize_limits;

typedef struct litryn_content_document_context
{
    const litryn_source *source;
    const litryn_authored_result *authored;
    litryn_source_id source_id;
    const litryn_publishing *publishing; /* Optional validated graph; borrowed during operation. */
    size_t story; /* Graph-local selected story, only with publishing; never edit authority. */
    /* Optional evaluated index replacing the graph's source-derived one: what reached calls
     * produced, with its numbers. Borrowed during operation; never edit authority. */
    const litryn_semantic_index *semantics;
    /* Optional, entries of that index (else the graph's): where its headings were set, for the
     * running heads of repeated text. NULL where layout has not placed the text owners. */
    const litryn_semantic_placements *placements;
    /* Optional: the pages page references read, where the last settle pass set their targets,
     * and where what they read is recorded (LANGUAGE_12 §12). NULL: every one is assumed. */
    const litryn_semantic_pages *pages;
} litryn_content_document_context;

typedef struct litryn_content_realize_request
{
    const litryn_content_value *value;
    const litryn_content_assembly *assembly; /* Exactly one of value or completed assembly. */
    litryn_content_handle root;
    litryn_u64
        identity; /* Caller identity for this immutable native value, not a global registry. */
    litryn_typography_baseline baseline;
    const litryn_content_document_context *document; /* Optional defaults, never inferred. */
    const litryn_content_binding *bindings;
    size_t binding_count;
    bool inline_only;
    litryn_content_realize_limits limits; /* Every limit is positive. */
    litryn_text_reuse text; /* Optional: keep the previous itemization's paragraphs. */
} litryn_content_realize_request;

typedef struct litryn_content_occurrence
{
    litryn_flow_owner owner;
    size_t parent, edge;
    bool invocation; /* Explicit authored call-placement boundary, including empty output. */
    bool forward;    /* Explicit permission declaration, never inferred from a reference. */
    size_t call;     /* Assembly-local call; SIZE_MAX outside a call or standalone realization. */
    litryn_u64 value_identity;
    litryn_content_generator generator;
    bool has_reference;
    size_t reference_call; /* Assembly-local supplier namespace; SIZE_MAX for standalone. */
    litryn_content_reference reference;
    litryn_authored_handle authored; /* AUTHORED only, no retained snapshot. */
    size_t context;
} litryn_content_occurrence;

typedef enum litryn_content_realize_outcome
{
    LITRYN_CONTENT_REALIZED,
    LITRYN_CONTENT_REALIZE_UNAVAILABLE_REFERENCE,
    LITRYN_CONTENT_REALIZE_DOCUMENT_REQUIRED,
    LITRYN_CONTENT_REALIZE_UNSUPPORTED_CONTENT,
    LITRYN_CONTENT_REALIZE_INVALID_PRESENTATION,
    LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT,
    LITRYN_CONTENT_REALIZE_INLINE_ONLY,
    LITRYN_CONTENT_REALIZE_LIMIT
} litryn_content_realize_outcome;

typedef struct litryn_content_realize_work
{
    size_t bindings, native_visits, authored_visits, fragments, references;
    size_t generated_bytes; /* Admitted generated Text bytes, including suppressed text. */
    size_t source_bytes; /* Materialized authored fragment reads; property/quantity reads below. */
    size_t depth;
    size_t allocations, peak_bytes;
    litryn_flow_budget flow;
    litryn_typography_work typography;
} litryn_content_realize_work;

typedef struct litryn_content_realize_report
{
    litryn_content_realize_outcome outcome;
    litryn_content_realization *result;
    bool has_occurrence;
    litryn_content_occurrence subject;       /* Copied diagnostic, valid without a partial graph. */
    litryn_authored_handle authored_subject; /* Property/structure supplier on authored refusal. */
    litryn_typography_outcome typography_outcome;
    litryn_typography_property property;
    litryn_quantity_outcome quantity_outcome;
    litryn_flow_limit limit;
    litryn_content_realize_work work;
} litryn_content_realize_report;

/* The call borrows immutable value/source/snapshot/bindings only while building.
 * Output owns all materialized bytes, property strings, occurrences and mappings;
 * no graph/source/VM pointer survives. Authored handles are metadata, not retained
 * snapshots or writable targets. Embedded typography retains copied association
 * metadata but no snapshot pointer; authored-only traversal APIs decline it.
 * Typesetting borrows the returned itemization and must die first.
 * Operational errors preserve *out. Semantic refusal publishes only the report.
 * Caller allocator remains live through destruction; no callbacks may mutate inputs. */
litryn_result litryn_content_realize(litryn_allocator allocator,
                                     const litryn_content_realize_request *request,
                                     litryn_content_realize_report *out);
/* Validate baseline/root defaults without traversing source content. Successful
 * report has no result; all temporary contexts are destroyed. */
litryn_result litryn_content_context_validate(litryn_allocator allocator,
                                              const litryn_content_document_context *document,
                                              litryn_typography_baseline baseline,
                                              litryn_content_realize_limits limits,
                                              litryn_content_realize_report *out);
void litryn_content_realization_destroy(litryn_content_realization *result);
const litryn_text_itemization *
litryn_content_realization_items(const litryn_content_realization *result);
size_t litryn_content_realization_occurrence_count(const litryn_content_realization *result);
litryn_result litryn_content_realization_occurrence(const litryn_content_realization *result,
                                                    size_t index, litryn_content_occurrence *out);
#endif
