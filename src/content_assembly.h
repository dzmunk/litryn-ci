#ifndef LITRYN_CONTENT_ASSEMBLY_H
#define LITRYN_CONTENT_ASSEMBLY_H

#include "content_realize.h"

/* VM-independent, operation-local assembly. Source and supplied values remain
 * borrowed and immutable until realization finishes. No executable callback is
 * stored. next() suspends at an actual reached invocation; supply() resumes with
 * its completed value. A completed assembly is a frozen occurrence/event forest. */
typedef struct litryn_content_assembly litryn_content_assembly;

typedef struct litryn_assembly_request
{
    litryn_content_document_context document;
    litryn_u64 revision, identity;
    size_t source_length, calls;
    litryn_content_realize_limits limits;
} litryn_assembly_request;

typedef enum litryn_assembly_outcome
{
    LITRYN_ASSEMBLY_READY,
    LITRYN_ASSEMBLY_NEEDS_CALL,
    LITRYN_ASSEMBLY_COMPLETE,
    LITRYN_ASSEMBLY_MULTIPLE_SETUP,
    LITRYN_ASSEMBLY_UNSUPPORTED,
    LITRYN_ASSEMBLY_CYCLE,
    LITRYN_ASSEMBLY_LIMIT
} litryn_assembly_outcome;

typedef struct litryn_assembly_work
{
    litryn_flow_budget flow;
    size_t root_children, authored, native, references, calls, reused_calls;
    size_t gap_bytes, preamble_bytes, occurrences, depth, allocations, peak_bytes;
} litryn_assembly_work;

typedef struct litryn_assembly_report
{
    litryn_assembly_outcome outcome;
    litryn_authored_handle setup, second_setup, subject;
    litryn_authored_origin setup_origin, second_setup_origin;
    size_t call, parent;
    litryn_flow_limit limit;
    litryn_assembly_work work;
} litryn_assembly_report;

typedef struct litryn_assembly_call
{
    litryn_authored_handle invocation;
    litryn_authored_origin whole;
    size_t parent_call; /* First demand ancestry; SIZE_MAX at document flow. */
    const litryn_content_value *value;
    litryn_u64 identity;
    size_t first_binding, binding_count;
} litryn_assembly_call;

typedef enum litryn_assembly_event_kind
{
    LITRYN_ASSEMBLY_ENTER,
    LITRYN_ASSEMBLY_SPACE,
    LITRYN_ASSEMBLY_SEPARATOR,
    LITRYN_ASSEMBLY_HEADING_END
} litryn_assembly_event_kind;

typedef struct litryn_assembly_event
{
    litryn_assembly_event_kind kind;
    bool authored, invocation, has_reference;
    /* A note's second ENTER, where \\endnotes collects it or after its text: its body, after its
     * number. A generated note's names its first ENTER's occurrence, its mark, in `mark`. */
    bool collected;
    size_t mark;
    size_t reference_call; /* Namespace introducing the carried reference. */
    litryn_authored_handle node;
    litryn_content_handle native;
    litryn_content_reference reference;
    size_t value, call, occurrence, parent, edge, depth;
    litryn_authored_origin origin; /* SPACE/SEPARATOR: actual structural trivia. */
} litryn_assembly_event;

litryn_result litryn_content_assembly_create(litryn_allocator allocator,
                                             const litryn_assembly_request *request,
                                             litryn_content_assembly **out);
/* Whether a node met in text is a problem that stands in for itself (LANGUAGE "Problems and their
 * stand-ins"): an invalid region, a missing node, a node carrying an issue of its own, or a call
 * the document's `stand_in` names. The assembly asks for it as a call, as it asks for a declared
 * command's. */
bool litryn_content_assembly_problem(const litryn_content_document_context *document,
                                     litryn_authored_handle node, litryn_authored_node_info info);
litryn_result litryn_content_assembly_next(litryn_content_assembly *assembly,
                                           litryn_assembly_report *out);
litryn_result litryn_content_assembly_supply(litryn_content_assembly *assembly,
                                             const litryn_content_value *value, litryn_u64 identity,
                                             const litryn_content_binding *bindings, size_t count);
void litryn_content_assembly_destroy(litryn_content_assembly *assembly);
/* Inspection never advances traversal. Invalid queries preserve outputs. */
litryn_result litryn_content_assembly_report(const litryn_content_assembly *assembly,
                                             litryn_assembly_report *out);
litryn_result litryn_content_assembly_request(const litryn_content_assembly *assembly,
                                              litryn_assembly_request *out);
size_t litryn_content_assembly_event_count(const litryn_content_assembly *assembly);
litryn_result litryn_content_assembly_event(const litryn_content_assembly *assembly, size_t index,
                                            litryn_assembly_event *out);
litryn_result litryn_content_assembly_call(const litryn_content_assembly *assembly, size_t index,
                                           litryn_assembly_call *out);

#endif
