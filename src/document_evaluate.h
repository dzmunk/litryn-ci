#ifndef LITRYN_DOCUMENT_EVALUATE_H
#define LITRYN_DOCUMENT_EVALUATE_H
#include "content_assembly.h"
#include "document_config.h"
#include "held_text.h"
#include "lua_runtime.h"
#include "semantic_index.h"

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
    litryn_authored_handle story_content; /* Original selected body, null with no story. */
    /* Its id, whole, held in the result's names; "" with no selected story. */
    const char *story_id;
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

/* What the source edits since a revision did, stated by the authored update before any story is
 * evaluated (PUBLISHING "The paragraph-local edit"): when `stated`, every edit since `since` up to
 * `revision` was a splice inside the text of root child `root_child`, and together they replaced
 * `was` consecutive body items of its text by the `count` items from `item` on. The root child and
 * its text are made anew; every other node keeps its handle but those `moved` names. `replaced`
 * lists the identities (1 + the handle, in the authored result of `since`) of every node the
 * replaced items held, themselves among them; with `paired` the made items stand node for node
 * for them, each with its handle (litryn_authored_update_measurement.body_paired).
 * `source` is the new less the old byte count. Every byte they changed is in [start, end) of
 * `revision`, which was [start, end - source) of `since`. `edited` is false when no edit was made.
 * The identities are borrowed while the statement is read. */
typedef struct litryn_document_local_edit
{
    bool stated, edited, paired;
    litryn_u64 since, revision;
    size_t root_child, item, count, was;
    const litryn_u64 *replaced;
    size_t replaced_count;
    const litryn_content_node_move *moved;
    size_t moved_count;
    size_t start, end;
    litryn_i64 source;
} litryn_document_local_edit;

typedef struct litryn_evaluated_view litryn_evaluated_view;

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
    /* Untrusted (LANGUAGE §9): no Lua runs, neither helpers nor a library's setup; each call
     * of a command with a Lua body shows, after the same native checks of its place, as read-only
     * generated Content marked "Needs trust" holding the call's source, so the page renders
     * before trust. Output hosts never set it: an untrusted document is never exported. */
    bool untrusted;
    /* Optional: see litryn_content_realize_request. Chunks are made with text.chunks, else with
     * the evaluation's own allocator argument: either must outlive every view of the result. */
    litryn_text_reuse text;
    /* Optional, with text.previous: the edits since the story's last evaluation, and the view
     * made from it (of revision local.since), which the evaluation may take but for the edited
     * item. Borrowed during the call. */
    litryn_document_local_edit local;
    const litryn_evaluated_view *last;
} litryn_document_request;

/* The outcome travels on the editor's wire (documentOutcome): each value is fixed, and a new one
 * is appended. */
typedef enum litryn_document_outcome
{
    LITRYN_DOCUMENT_EVALUATED,
    LITRYN_DOCUMENT_CONTEXT,
    LITRYN_DOCUMENT_ASSEMBLY,
    LITRYN_DOCUMENT_SETUP,
    LITRYN_DOCUMENT_CALL,
    LITRYN_DOCUMENT_REALIZATION = 6,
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
    /* The problem a located refusal is, when it has one (problem 3000 + hint); diagnostic then
     * holds its text. */
    litryn_publishing_hint hint;
    /* Nonzero when the refusal arose in a library's setup or manifest: one more than its \\use's
     * row in the uses of the graph the evaluation read (litryn_publishing_view.uses). Origin and
     * runtime origins are then offsets in its bytes, never in the document's. */
    size_t library;
    litryn_assembly_report assembly;
    litryn_content_realize_report realization; /* result always NULL here. */
    litryn_content_drive_outcome local;        /* How a stated edit was taken. */
    litryn_luajit_view runtime; /* Scalar metadata only; all pointer fields cleared. */
    /* The diagnostic, runtime.diagnostic_length bytes whole and then NUL; NULL for none. Static
     * text, or held in `text`, which the report owns until litryn_document_report_release. A copy
     * of the report shares its text: one owner releases it, and a holder that outlives that owner
     * holds it again. */
    const unsigned char *diagnostic;
    litryn_held_text text;
} litryn_document_report;

/* Gives back the text a report holds; idempotent, and a zeroed report holds none. */
void litryn_document_report_release(litryn_document_report *);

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
/* What those calls made that a graph draws (LANGUAGE §5, §9): every visual in generated text
 * and every generated figure's picture, by spelling, each once; NULL for none. Lives with the
 * collection. */
const litryn_publishing_pictures *
litryn_document_semantics_pictures(const litryn_document_semantics *);
litryn_document_semantics *litryn_document_semantics_retain(litryn_document_semantics *);
void litryn_document_semantics_release(litryn_document_semantics *);
litryn_result litryn_document_composition(const litryn_document_result *,
                                          litryn_composition_spec *);
/* The `protrusion-amounts` table its composition names by digest, held while it lives. */
const litryn_protrusion_tables *litryn_document_protrusion_tables(const litryn_document_result *);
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
/* Whether the driver made its realization from the story's last one for a stated edit
 * (litryn_content_realize_driven). */
bool litryn_document_driven(const litryn_document_result *result);
/* Whether the realization the driver made it from was `view`'s: the last view its request named,
 * by that view's identity and story. */
bool litryn_document_driven_from(const litryn_document_result *result,
                                 const litryn_evaluated_view *view);
/* The generated Content standing in, in order met: for each problem in text, its bytes in a
 * problem mark (LANGUAGE "Problems and their stand-ins"); untrusted
 * (litryn_document_request.untrusted), the needs-trust Content for each call, as
 * litryn_document_call's results stand for the calls a trusted one ran. */
size_t litryn_document_stand_in_count(const litryn_document_result *result);
/* How many of those stand in for problems: a document with any is never written as final
 * output. */
size_t litryn_document_problem_count(const litryn_document_result *result);
/* How many options outside the text (a style's, the document's) its evaluation read as not
 * written, each listed among litryn_document_unknown: problems no key of the text holds. */
size_t litryn_document_left_out(const litryn_document_result *result);
/* Each call to no command among them, located, its label the name written, and each call in text
 * with an option or value in error (LITRYN_SEMANTIC_CALL_IN_ERROR, its code that problem's). */
size_t litryn_document_unknown_count(const litryn_document_result *result);
const litryn_semantic_issue *litryn_document_unknown(const litryn_document_result *result,
                                                     size_t index);
const litryn_content_value *litryn_document_stand_in(const litryn_document_result *result,
                                                     size_t index);
/* Each call assembly met, in order, is answered by the next call that ran or by the next
 * stand-in: whether a stand-in answered call `index`. */
size_t litryn_document_answer_count(const litryn_document_result *result);
bool litryn_document_answered_by_stand_in(const litryn_document_result *result, size_t index);
/* Whether that stand-in is a problem's: its bytes, which the editor marks on the page. */
bool litryn_document_answered_by_problem(const litryn_document_result *result, size_t index);
size_t litryn_document_call_count(const litryn_document_result *result);
litryn_result litryn_document_call(const litryn_document_result *result, size_t index,
                                   litryn_luajit_view *out);
#endif
