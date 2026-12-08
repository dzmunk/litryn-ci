#ifndef LITRYN_DOCUMENT_EVALUATE_H
#define LITRYN_DOCUMENT_EVALUATE_H
#include "content_assembly.h"
#include "document_config.h"
#include "lua_runtime.h"

/* Optional explicit execution service. No parser, editor, realizer or typesetter
 * invokes it. One immutable source/snapshot, zero or one direct-root setup. */
typedef struct litryn_document_result litryn_document_result;

typedef struct litryn_document_identity
{
    litryn_u64 evaluation, revision;
    litryn_source_id source_id;
    size_t source_length;
    litryn_authored_handle setup; /* Null when absent; copied metadata only. */
    const litryn_source
        *story_source; /* Comparison-only tokens; original owners stay alive for editing. */
    const litryn_authored_result *story_authored;
    litryn_authored_handle story_content;      /* Original selected body, null with no story. */
    char story_id[LITRYN_PUBLISHING_ID_BYTES]; /* Empty with no selected story. */
} litryn_document_identity;

typedef struct litryn_document_limits
{
    size_t calls, storage_bytes;
    size_t payload_bytes, table_entries;
    litryn_u64 instructions, native_operations;
    size_t registry_visits, registry_bytes, binding_visits, binding_bytes;
    size_t graph_nodes, graph_edges, graph_bytes;
    /* Cumulative context validation + assembly + final realization work. */
    litryn_content_realize_limits flow;
} litryn_document_limits;

typedef struct litryn_document_request
{
    litryn_content_document_context document;
    litryn_u64 revision, identity;
    size_t source_length;
    litryn_typography_baseline baseline;
    litryn_document_limits limits;
    litryn_luajit_limits operation;
    litryn_command_limits registry, binding;
    size_t registrations;
    /* Untrusted (LANGUAGE_12 §9a): no Lua runs, neither helpers nor a library's setup; each call
     * of a command with a Lua body shows, after the same native checks of its place, as read-only
     * generated Content marked "Needs trust" holding the call's source, so the page renders
     * before trust. Output hosts never set it: an untrusted document is never exported. */
    bool untrusted;
    /* Optional: see litryn_content_realize_request. Chunks are made with text.chunks, else with
     * the evaluation's own allocator argument: either must outlive every view of the result. */
    litryn_text_reuse text;
} litryn_document_request;

typedef enum litryn_document_outcome
{
    LITRYN_DOCUMENT_EVALUATED,
    LITRYN_DOCUMENT_CONTEXT,
    LITRYN_DOCUMENT_ASSEMBLY,
    LITRYN_DOCUMENT_SETUP,
    LITRYN_DOCUMENT_CALL,
    LITRYN_DOCUMENT_UNKNOWN_COMMAND,
    LITRYN_DOCUMENT_REALIZATION,
    LITRYN_DOCUMENT_LIMIT,
    LITRYN_DOCUMENT_COMPOSITION,
    LITRYN_DOCUMENT_MANIFEST
} litryn_document_outcome;

typedef enum litryn_document_limit
{
    LITRYN_DOCUMENT_LIMIT_NONE,
    LITRYN_DOCUMENT_LIMIT_STORAGE,
    LITRYN_DOCUMENT_LIMIT_PAYLOAD,
    LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS,
    LITRYN_DOCUMENT_LIMIT_NATIVE,
    LITRYN_DOCUMENT_LIMIT_TABLE,
    LITRYN_DOCUMENT_LIMIT_REGISTRY,
    LITRYN_DOCUMENT_LIMIT_BINDING,
    LITRYN_DOCUMENT_LIMIT_GRAPH,
    LITRYN_DOCUMENT_LIMIT_FLOW
} litryn_document_limit;

typedef struct litryn_document_work
{
    size_t preparations, replays, callbacks;
    size_t payload_bytes, table_entries;
    litryn_u64 instructions, native_operations;
    size_t registry_visits, registry_bytes, binding_visits, binding_bytes;
    size_t graph_nodes, graph_edges, graph_bytes;
    size_t allocations, live_bytes, peak_bytes;
    litryn_content_realize_work context, realization;
    litryn_assembly_work assembly;
} litryn_document_work;

typedef struct litryn_document_call_route
{
    size_t call, parent_call;
    litryn_authored_handle invocation;
    litryn_authored_origin whole;
} litryn_document_call_route;

typedef struct litryn_document_report
{
    litryn_document_outcome outcome;
    litryn_document_limit limit;
    litryn_document_result *result; /* Only EVALUATED. */
    litryn_document_identity identity;
    litryn_authored_handle setup, invocation;
    size_t call;
    /* Refusal: innermost first, copied first-demand call ancestry. This is not
     * the complete output occurrence path; realization.subject retains that ID.
     * At most 32 entries; route_truncated explicitly reports a longer route. */
    litryn_document_call_route route[32];
    size_t route_count;
    bool route_truncated;
    litryn_document_work work;
    litryn_composition_resolution composition;
    litryn_command_manifest_outcome manifest;
    /* Where the refusal stands: for MANIFEST, or SETUP with invocation.outcome COMMAND_MANIFEST,
     * the declaration; for ASSEMBLY, a \\lua island anywhere but the file root. */
    litryn_authored_origin origin;
    bool has_origin;
    /* Nonempty when the refusal arose in this library's setup or manifest: origin and
     * runtime origins are then offsets in its bytes, never in the document's. */
    char library[LITRYN_PUBLISHING_ID_BYTES];
    litryn_assembly_report assembly;
    litryn_content_realize_report realization; /* result always NULL here. */
    litryn_luajit_view runtime;    /* Scalar metadata only; all pointer fields cleared. */
    unsigned char diagnostic[256]; /* Bounded owned prefix; runtime length reflects it. */
} litryn_document_report;

/* Borrowed inputs stay immutable until return. Operational errors preserve *out.
 * Semantic refusal owns only copied report metadata, never a partial document.
 * Success owns all values, bound fields, manifest, materialized flow and provenance.
 * Source/snapshot/request may die after return. Handles are metadata, not retained
 * snapshots. Typesetting borrows items; destroy it before the document result.
 * Allocator remains alive until destroy. No inspection operation executes Lua. */
litryn_result litryn_document_evaluate(litryn_allocator allocator,
                                       const litryn_document_request *request,
                                       litryn_document_report *out);
/* What every reached call of a document's source stories finally contains, in logical order: the
 * evaluated semantic index. It runs the same calls in the same fresh VMs as evaluation, stops
 * before realization, and is passed back through document.semantics, so a story's numbers and
 * references see every story. Shared by reference: a publication holds it as long as it may
 * recompose. *out stays NULL when no story can generate anything, and on any refusal or limit,
 * which evaluation of the same story then reports at its own place. Requires document.publishing.
 */
typedef struct litryn_document_semantics litryn_document_semantics;

litryn_result litryn_document_semantics_collect(litryn_allocator allocator,
                                                const litryn_document_request *request,
                                                litryn_document_semantics **out);
const litryn_semantic_index *litryn_document_semantics_index(const litryn_document_semantics *);
/* Reached calls this collection ran. */
size_t litryn_document_semantics_calls(const litryn_document_semantics *);
litryn_document_semantics *litryn_document_semantics_retain(litryn_document_semantics *);
void litryn_document_semantics_release(litryn_document_semantics *);
litryn_result litryn_document_composition(const litryn_document_result *,
                                          litryn_composition_spec *);
void litryn_document_destroy(litryn_document_result *result);
litryn_result litryn_document_get_identity(const litryn_document_result *result,
                                           litryn_document_identity *out);
/* Optional source excerpt acquisition check. The ORIGINAL evaluation source must
 * still be alive for this operation, even when testing a different supplied source.
 * Checks the exact source object and committed association, not just equal bytes or
 * owner-local revision numbers. The token is never a publication ID or serialized;
 * ordinary detached getters/destruction do not read it or require a live source. */
litryn_result litryn_document_validate_live_source(const litryn_document_result *result,
                                                   const litryn_source *source);
const litryn_content_realization *litryn_document_realization(const litryn_document_result *result);
/* Untrusted (litryn_document_request.untrusted): the needs-trust Content standing for each call,
 * in call order, as litryn_document_call's results stand for the calls a trusted one ran. */
size_t litryn_document_stand_in_count(const litryn_document_result *result);
const litryn_content_value *litryn_document_stand_in(const litryn_document_result *result,
                                                     size_t index);
size_t litryn_document_call_count(const litryn_document_result *result);
litryn_result litryn_document_call(const litryn_document_result *result, size_t index,
                                   litryn_luajit_view *out);
litryn_result litryn_document_environment(const litryn_document_result *result,
                                          litryn_luajit_view *out);
#endif
