#include "document_evaluate.h"
#include "authored_value.h"
#include "evaluated_view.h"
#include "library.h"
#include "litryn/vector.h"
#include "problem_text.h"
#include "utf8.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* How a call assembly met was answered (litryn_document_result.answers). */
enum
{
    ANSWER_RAN,
    ANSWER_STAND_IN,
    ANSWER_PROBLEM
};

struct litryn_document_result
{
    litryn_allocator allocator;
    litryn_document_work work;
    litryn_document_identity identity;
    litryn_composition_spec composition;
    /* The `protrusion-amounts` table `composition` names, held by its digest. */
    litryn_protrusion_tables protrusion;
    const litryn_source *source_identity; /* Optional live-association check only. */
    size_t capacity;
    bool limited, failed;
    litryn_luajit_result *prepared;
    /* One registry per used library with a reached call, prepared on first demand. A call
     * loads only its owner's setup: libraries never share a VM with each other or the
     * document, so isolation and work stay per call. */
    litryn_luajit_result **library_prepared; /* One per graph use, allocated on first need. */
    size_t library_prepared_count;
    litryn_u32 page_number;
    const char *page_label; /* Held whole in `names`, however long; "" for none. */
    litryn_vector calls;
    /* Each problem's marked bytes and, untrusted, each call's needs-trust Content, owned here. */
    litryn_vector stand_ins;
    size_t problems; /* How many of the stand-ins are problems'. */
    size_t left_out; /* Options outside the text read as not written (litryn_document_left_out). */
    /* An answer per call assembly met, in its order: a call that ran, a needs-trust stand-in or a
     * problem's. A trusted document's problems stand in among the calls that ran. */
    litryn_vector answers;
    litryn_vector unknown;  /* litryn_semantic_issue: each call to no command, in order met. */
    litryn_held_text names; /* The names those issues hold. */
    litryn_content_realization *realized;
    bool driven; /* litryn_document_driven */
    /* The view whose realization the driver made it from: its identity and story
     * (litryn_document_driven_from). */
    litryn_evaluated_identity driven_from;
    litryn_authored_handle driven_story;
};

/* Filling an evaluated index, one story at a time. */
typedef struct semantic_pass
{
    litryn_semantic_index *out;
    const litryn_semantic_index *authored;
    bool *seen; /* An authored entry forwarded twice counts once. */
    size_t story;
    bool reading, non_printing;
    size_t calls;
    /* What Lua in text made (litryn_document_semantics_pictures): each visual's spelling, its
     * bytes in `spelled`, as offsets until the collection ends. */
    litryn_vector *pictures, *spelled;
    litryn_content_handle figure_picture; /* The last generated figure's, which is no text's. */
} semantic_pass;

/* A picture while collecting: its spelling at `offset` in the pass's bytes. */
typedef struct picture_record
{
    size_t offset, length;
    litryn_authored_origin call;
    bool in_text;
} picture_record;

typedef struct coordinator
{
    const litryn_document_request *request;
    litryn_document_result *result;
    litryn_allocator allocator;
    litryn_document_report report;
    litryn_content_assembly *assembly;
    litryn_vector bindings;
    semantic_pass *pass; /* Stop before realization and record what this story holds. */
    litryn_command_manifest *declared; /* This document's signatures, for its own calls. */
    litryn_command_returns returns;    /* What the call being evaluated declares it returns. */
    const litryn_publishing_use *use;  /* The library owning the current call, else NULL. */
    size_t use_index;
    bool qualified; /* That call names its library; false in the library's artwork. */
    /* The document's shared values, read by call arguments; NULL without a publishing graph. */
    litryn_publishing_names scope;
    /* A library's list an argument names: its items read the library's own values. */
    litryn_publishing_names library_scope;
    const litryn_quantity_names *names;
    litryn_command_values values; /* The scope's colours, paints, outlines and lists. */
} coordinator;

/* A colour, paint, outline or list argument, read in the document as its fields are. */
static litryn_result read_argument(void *user, litryn_authored_handle value,
                                   litryn_command_type type, litryn_command_resolved *out)
{
    coordinator *c = user;
    const litryn_publishing_argument_kind kind =
        type == LITRYN_COMMAND_COLOR   ? LITRYN_PUBLISHING_ARGUMENT_COLOR
        : type == LITRYN_COMMAND_PAINT ? LITRYN_PUBLISHING_ARGUMENT_PAINT
        : type == LITRYN_COMMAND_LIST  ? LITRYN_PUBLISHING_ARGUMENT_LIST
                                       : LITRYN_PUBLISHING_ARGUMENT_GEOMETRY;
    litryn_publishing_argument got;
    litryn_result s = litryn_publishing_names_argument(&c->scope, value, kind, &got);
    if (s == LITRYN_OK)
    {
        *out = (litryn_command_resolved){.admitted = got.admitted,
                                         .rgb_colour = got.rgb_colour,
                                         .rgb = got.rgb,
                                         .list = got.list};
        if (got.list_authored != NULL)
        {
            out->list_source = got.list_source;
            out->list_id = got.list_id;
            out->list_authored = got.list_authored;
            out->list_names = litryn_publishing_names_init(
                &c->library_scope, got.list_graph, got.list_source, got.list_id, got.list_authored);
        }
    }
    return s;
}

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

static litryn_u64 minimum64(litryn_u64 a, litryn_u64 b)
{
    return a < b ? a : b;
}

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_document_result *r = user;
    if (r->failed || r->limited)
    {
        return NULL;
    }
    if (size > r->capacity - r->work.live_bytes)
    {
        r->limited = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(r->allocator, size, alignment, &p) != LITRYN_OK)
    {
        r->failed = true;
        return NULL;
    }
    r->work.live_bytes += size;
    ++r->work.allocations;
    if (r->work.live_bytes > r->work.peak_bytes)
    {
        r->work.peak_bytes = r->work.live_bytes;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    litryn_document_result *r = user;
    if (p != NULL)
    {
        r->work.live_bytes -= size;
        litryn_deallocate(r->allocator, p, size, alignment);
    }
}

static bool limit(coordinator *c, litryn_document_limit reason)
{
    c->report.outcome = LITRYN_DOCUMENT_LIMIT;
    c->report.limit = reason;
    return false;
}

static bool flow_remaining(coordinator *c, litryn_content_realize_limits *out)
{
    const litryn_document_work *w = &c->result->work;
    const litryn_flow_budget *a = &w->context.flow;
    const litryn_flow_budget *b = &w->assembly.flow;
    *out = c->request->limits.flow;
#define REMAIN(field, member) \
    do \
    { \
        if (a->member >= out->field || b->member >= out->field - a->member) \
            return limit(c, LITRYN_DOCUMENT_LIMIT_FLOW); \
        out->field -= a->member + b->member; \
    } while (0)
    REMAIN(visits, visits);
    REMAIN(inspected_bytes, bytes);
    REMAIN(records, records);
    REMAIN(logical_bytes, logical);
    REMAIN(persistent_empty, persistent_empty);
#undef REMAIN
    return true;
}

static bool operation_remaining(coordinator *c, litryn_luajit_command_request *out)
{
    const litryn_document_request *r = c->request;
    const litryn_document_limits *l = &r->limits;
    const litryn_document_work *w = &c->result->work;
    litryn_luajit_request target = {.source = r->document.source,
                                    .authored = r->document.authored,
                                    .source_id = r->document.source_id,
                                    .revision = r->revision,
                                    .source_length = r->source_length,
                                    .site = c->report.setup};
    litryn_luajit_call_source call = {0};
    const litryn_command_manifest *declared = c->declared;
    if (c->use)
    {
        const litryn_library_view library = litryn_library_module_view(c->use->module);
        declared = library.manifest;
        target = (litryn_luajit_request){.source = library.source,
                                         .authored = library.authored,
                                         .source_id = library.source_id,
                                         .revision = litryn_source_revision(library.source),
                                         .source_length = litryn_source_length(library.source),
                                         .site = library.setup,
                                         .style_qualifier = c->use->library};
        litryn_publishing_view values;
        if (litryn_publishing_get(library.graph, &values) == LITRYN_OK)
        {
            target.library_values[0].first = values.value_count ? &values.values[0].id : NULL;
            target.library_values[0].stride = sizeof(*values.values);
            target.library_values[0].count = values.value_count;
            target.library_values[1].first = values.field_count ? &values.fields[0].id : NULL;
            target.library_values[1].stride = sizeof(*values.fields);
            target.library_values[1].count = values.field_count;
            target.library_artworks.first = values.owner_count ? &values.owners[0].id : NULL;
            target.library_artworks.stride = sizeof(*values.owners);
            target.library_artworks.count = values.owner_count;
        }
        call = (litryn_luajit_call_source){.source = r->document.source,
                                           .authored = r->document.authored,
                                           .source_id = r->document.source_id,
                                           .revision = r->revision,
                                           .source_length = r->source_length,
                                           .qualified = c->qualified};
    }
    *out = (litryn_luajit_command_request){
        .setup = {.source = target.source,
                  .authored = target.authored,
                  .source_id = target.source_id,
                  .revision = target.revision,
                  .source_length = target.source_length,
                  .site = target.site,
                  .style_qualifier = target.style_qualifier,
                  .library_values = {target.library_values[0], target.library_values[1]},
                  .library_artworks = target.library_artworks,
                  .page_number = c->result->page_number,
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = r->operation},
        .invocation = c->report.invocation,
        .identity = c->result->answers.length + 1,
        .registrations = r->registrations,
        .registry = r->registry,
        .binding = r->binding,
        .declared = declared,
        .call = call,
        .names = c->names,
        .values = c->names ? &c->values : NULL};
    out->setup.page_label = c->result->page_label;
    out->setup.page_label_length = strlen(c->result->page_label);
#define CAP(field, target, cause) \
    do \
    { \
        if (w->field >= l->field) \
            return limit(c, cause); \
        out->target = minimum(out->target, l->field - w->field); \
    } while (0)
    CAP(payload_bytes, setup.limits.payload_bytes, LITRYN_DOCUMENT_LIMIT_PAYLOAD);
    CAP(table_entries, setup.limits.table_entries, LITRYN_DOCUMENT_LIMIT_TABLE);
    CAP(registry_bytes, registry.bytes, LITRYN_DOCUMENT_LIMIT_REGISTRY);
    CAP(binding_bytes, binding.bytes, LITRYN_DOCUMENT_LIMIT_BINDING);
    CAP(registry_visits, registry.visits, LITRYN_DOCUMENT_LIMIT_REGISTRY);
    CAP(binding_visits, binding.visits, LITRYN_DOCUMENT_LIMIT_BINDING);
    CAP(graph_nodes, setup.limits.content.nodes, LITRYN_DOCUMENT_LIMIT_GRAPH);
    CAP(graph_edges, setup.limits.content.edges, LITRYN_DOCUMENT_LIMIT_GRAPH);
    CAP(graph_bytes, setup.limits.content.text_bytes, LITRYN_DOCUMENT_LIMIT_GRAPH);
#undef CAP
    if (w->instructions >= l->instructions)
    {
        return limit(c, LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS);
    }
    if (w->native_operations >= l->native_operations)
    {
        return limit(c, LITRYN_DOCUMENT_LIMIT_NATIVE);
    }
    out->setup.limits.instructions =
        minimum64(out->setup.limits.instructions, l->instructions - w->instructions);
    out->setup.limits.native_operations =
        minimum64(out->setup.limits.native_operations, l->native_operations - w->native_operations);
    return true;
}

static void account(coordinator *c, const litryn_luajit_view *v)
{
    litryn_document_work *w = &c->result->work;
    /* Every increment was admitted by the remaining allowance before execution. */
    w->payload_bytes += v->work.source_bytes;
    w->instructions += v->work.hook_polls;
    w->native_operations += v->work.native_operations;
    w->table_entries += v->work.table_entries;
    w->registry_visits += v->invocation.registry_visits;
    w->registry_bytes += v->invocation.registry_bytes;
    w->binding_visits += v->invocation.binding.work.flow.visits;
    w->binding_bytes += v->invocation.binding.work.flow.bytes;
    w->graph_nodes += v->work.content.nodes;
    w->graph_edges += v->work.content.edges;
    w->graph_bytes += v->work.content.text_bytes;
    w->callbacks += v->work.callback_executions;
}

void litryn_document_report_release(litryn_document_report *report)
{
    if (report)
    {
        litryn_held_text_destroy(&report->text);
        report->diagnostic = NULL;
        report->runtime.diagnostic_length = 0;
    }
}

/* The report's diagnostic: `message`, static text, as it stands. */
static void said(coordinator *c, const char *message)
{
    c->report.diagnostic = (const unsigned char *)message;
    c->report.runtime.diagnostic_length = strlen(message);
}

/* The report's diagnostic: `length` bytes held whole in the report's own text. */
static litryn_result said_held(coordinator *c, const void *bytes, size_t length)
{
    const char *held = "";
    const litryn_result s = litryn_held_text_hold(&c->report.text, bytes, length, &held);
    if (s == LITRYN_OK)
    {
        c->report.diagnostic = (const unsigned char *)held;
        c->report.runtime.diagnostic_length = length;
    }
    return s;
}

static void located(coordinator *c, litryn_authored_origin origin, litryn_publishing_hint hint);

static litryn_result runtime_refusal(coordinator *c, const litryn_luajit_view *v, bool preparation)
{
    c->report.outcome = preparation ? LITRYN_DOCUMENT_SETUP : LITRYN_DOCUMENT_CALL;
    if (c->use && preparation)
    {
        c->report.library = c->use_index + 1;
    }
    c->report.runtime = *v;
    litryn_luajit_view *copy = &c->report.runtime;
    copy->diagnostic_length = 0;
    copy->diagnostic = NULL;
    const litryn_result s = said_held(c, v->diagnostic, v->diagnostic_length);
    copy->bytes = NULL;
    copy->content = NULL;
    copy->dependencies = NULL;
    copy->runtime_commit = NULL;
    copy->runtime_version = NULL;
    copy->invocation.registrations = NULL;
    copy->invocation.manifest = NULL;
    copy->invocation.binding.result = NULL;
    /* An option the called command does not take is located at it, as a built-in command's is
     * (problem 3018). */
    litryn_authored_node_info n;
    litryn_authored_origin o;
    if (!preparation && v->invocation.binding.outcome == LITRYN_COMMAND_UNKNOWN_INPUT &&
        litryn_authored_handle_is_valid(v->invocation.binding.subject) &&
        litryn_authored_result_node(c->request->document.authored, v->invocation.binding.subject,
                                    &n) == LITRYN_OK)
    {
        for (size_t i = 0; i < n.origin_count; ++i)
        {
            if (litryn_authored_result_origin(c->request->document.authored,
                                              v->invocation.binding.subject, i, &o) == LITRYN_OK &&
                o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
            {
                located(c, o, LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION);
                break;
            }
        }
    }
    return s;
}

/* Declarations are data: refused before setup runs, located at the part in error with the
 * problem of its kind. */
static void manifest_refusal(coordinator *c, litryn_command_manifest_outcome outcome,
                             litryn_authored_origin origin)
{
    c->report.outcome = LITRYN_DOCUMENT_MANIFEST;
    c->report.manifest = outcome;
    located(c, origin,
            outcome == LITRYN_COMMAND_MANIFEST_DUPLICATE ? LITRYN_PUBLISHING_HINT_DECLARATION_NAME
            : outcome == LITRYN_COMMAND_MANIFEST_NAME || outcome == LITRYN_COMMAND_MANIFEST_LIMIT
                ? LITRYN_PUBLISHING_HINT_COMMAND_DECLARATION
                : LITRYN_PUBLISHING_HINT_COMMAND_FORM);
}

/* The first \\lua island at or below h, by children and entries, within a small bound: a
 * refusal's supplier is a style, a \\format or a text run, never a whole story. */
static bool lua_below(const litryn_authored_result *authored, litryn_authored_handle h,
                      size_t depth, size_t *visits, litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    if (depth > 64 || ++*visits > 4096 || litryn_authored_result_node(authored, h, &n) != LITRYN_OK)
    {
        return false;
    }
    if (n.kind == LITRYN_AUTHORED_LUA)
    {
        *out = h;
        return true;
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        if (litryn_authored_result_child(authored, h, i, &child) == LITRYN_OK &&
            lua_below(authored, child, depth + 1, visits, out))
        {
            return true;
        }
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        if (litryn_authored_result_entry(authored, h, i, &entry) == LITRYN_OK &&
            lua_below(authored, entry.target, depth + 1, visits, out))
        {
            return true;
        }
    }
    return false;
}

/* The problem a typography refusal is: a cause a declaration shares has the declaration's. */
static litryn_publishing_hint typography_hint(litryn_typography_outcome t)
{
    switch (t)
    {
        case LITRYN_TYPOGRAPHY_INVALID_PROPERTY_VALUE:
        case LITRYN_TYPOGRAPHY_PROPERTY_TYPE_ERROR:
        case LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE:
            return LITRYN_PUBLISHING_HINT_VALUE_KIND;
        case LITRYN_TYPOGRAPHY_AMBIGUOUS_CONTRIBUTION:
            return LITRYN_PUBLISHING_HINT_OPTION_TWICE;
        case LITRYN_TYPOGRAPHY_STYLES_CONFLICT:
            return LITRYN_PUBLISHING_HINT_STYLES_CONFLICT;
        case LITRYN_TYPOGRAPHY_ROW_COLUMNS:
            return LITRYN_PUBLISHING_HINT_ROW_COLUMNS;
        case LITRYN_TYPOGRAPHY_QUANTITY_CONTEXT_ERROR:
            return LITRYN_PUBLISHING_HINT_VALUE_CONTEXT;
        case LITRYN_TYPOGRAPHY_OVERFLOW:
            return LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW;
        case LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE:
            return LITRYN_PUBLISHING_HINT_MISPLACED;
        case LITRYN_TYPOGRAPHY_UNKNOWN_STYLE:
            return LITRYN_PUBLISHING_HINT_STYLE_UNKNOWN;
        case LITRYN_TYPOGRAPHY_INDENT_PAST_EDGE:
            return LITRYN_PUBLISHING_HINT_INDENT_EDGE;
        case LITRYN_TYPOGRAPHY_ANCHOR_UNPLACED:
            return LITRYN_PUBLISHING_HINT_ANCHOR_PLACE;
        case LITRYN_TYPOGRAPHY_ANCHOR_SIZE:
            return LITRYN_PUBLISHING_HINT_ANCHOR_POSITION;
        case LITRYN_TYPOGRAPHY_ANCHOR_EDGE_SITE:
            return LITRYN_PUBLISHING_HINT_ANCHOR_SITE;
        case LITRYN_TYPOGRAPHY_ANCHOR_CELL_SITE:
            return LITRYN_PUBLISHING_HINT_ANCHOR_CELL;
        case LITRYN_TYPOGRAPHY_ANCHOR_MARGIN_CAPTION:
            return LITRYN_PUBLISHING_HINT_MARGIN_CAPTION;
        case LITRYN_TYPOGRAPHY_MATH_SITE:
            return LITRYN_PUBLISHING_HINT_MATH_SITE;
        case LITRYN_TYPOGRAPHY_ANCHOR_WRAP:
            return LITRYN_PUBLISHING_HINT_TEXT_WRAP;
        case LITRYN_TYPOGRAPHY_FIGURE_WRAP:
            return LITRYN_PUBLISHING_HINT_FIGURE_WRAP;
        case LITRYN_TYPOGRAPHY_WRAP_FORM:
            return LITRYN_PUBLISHING_HINT_WRAP_FORM;
        case LITRYN_TYPOGRAPHY_WRAP_OUTLINE:
            return LITRYN_PUBLISHING_HINT_WRAP_OUTLINE;
        case LITRYN_TYPOGRAPHY_GRADIENT_LINE:
            return LITRYN_PUBLISHING_HINT_GRADIENT_STROKE;
        case LITRYN_TYPOGRAPHY_PICTURE_SCALE:
            return LITRYN_PUBLISHING_HINT_PICTURE_SCALE;
        case LITRYN_TYPOGRAPHY_OBJECT_BOX:
        case LITRYN_TYPOGRAPHY_OBJECT_HALF_BOX:
            return LITRYN_PUBLISHING_HINT_GROUP_BOX;
        case LITRYN_TYPOGRAPHY_OBJECT_EXTENT:
        case LITRYN_TYPOGRAPHY_DRAWN_EXTENT:
            return LITRYN_PUBLISHING_HINT_PICTURE_SIZE;
        case LITRYN_TYPOGRAPHY_OWNED_FEATURE:
            return LITRYN_PUBLISHING_HINT_FEATURES;
        case LITRYN_TYPOGRAPHY_GENERATED_UNDRAWN:
            return LITRYN_PUBLISHING_HINT_LUA_VISUAL_CHANGED;
        case LITRYN_TYPOGRAPHY_EQUATION_END:
            return LITRYN_PUBLISHING_HINT_EQUATION_END;
        case LITRYN_TYPOGRAPHY_LIST_COUNTER:
            return LITRYN_PUBLISHING_HINT_LIST_COUNTER;
        case LITRYN_TYPOGRAPHY_LIST_MARKER:
            return LITRYN_PUBLISHING_HINT_LIST_MARKER;
        case LITRYN_TYPOGRAPHY_LIST_DEPTH:
            return LITRYN_PUBLISHING_HINT_MISPLACED; /* Listed as 2002 where it stands in. */
        case LITRYN_TYPOGRAPHY_ALIGN_SPINE:
            return LITRYN_PUBLISHING_HINT_ALIGN_SPINE;
        case LITRYN_TYPOGRAPHY_NOTE_BOX:
            return LITRYN_PUBLISHING_HINT_NOTE_BOX;
        case LITRYN_TYPOGRAPHY_RESOLVED:
            break;
    }
    return LITRYN_PUBLISHING_HINT_CONTENT;
}

/* A located refusal: its problem, and that problem's text as the diagnostic. */
static void located(coordinator *c, litryn_authored_origin origin, litryn_publishing_hint hint)
{
    c->report.origin = origin;
    c->report.has_origin = true;
    c->report.hint = hint;
    said(c, litryn_publishing_hint_message(hint));
}

/* A refusal at a call to no command, whose stand-in cannot stand where it is written (a figure's
 * picture is no text): the problem is that no command has its name, which it names. */
static litryn_result unknown_refused(coordinator *c, litryn_authored_origin at)
{
    const litryn_semantic_issue *unknown = c->result->unknown.data;
    for (size_t i = 0; i < c->result->unknown.length; ++i)
    {
        if (unknown[i].origin.source_entry == at.source_entry &&
            unknown[i].origin.start == at.start && unknown[i].origin.length == at.length)
        {
            located(c, at, LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN);
            const size_t name = strlen(unknown[i].label);
            if (!name)
            {
                return LITRYN_OK;
            }
            /* The problem's text, then the name in parentheses, whole. */
            const size_t length = c->report.runtime.diagnostic_length;
            if (name > SIZE_MAX - length - 3)
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            char *text = NULL;
            const litryn_result s =
                litryn_held_text_make(&c->report.text, length + name + 3, &text);
            if (s != LITRYN_OK)
            {
                return s;
            }
            memcpy(text, c->report.diagnostic, length);
            memcpy(text + length, " (", 2);
            memcpy(text + length + 2, unknown[i].label, name);
            text[length + name + 2] = ')';
            c->report.diagnostic = (const unsigned char *)text;
            c->report.runtime.diagnostic_length = length + name + 3;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The problem (LANGUAGE "Problems and their stand-ins") for which graph `p` left out what lies
 * within the bytes `o`, a call written in text or one it holds (a figure's picture), which text
 * reads as not drawn; LITRYN_PUBLISHING_HINT_NONE when it left out nothing there. */
static litryn_publishing_hint left_out_within(const litryn_publishing *p, litryn_authored_origin o)
{
    litryn_publishing_view graph;
    if (!p || litryn_publishing_get(p, &graph) != LITRYN_OK)
    {
        return LITRYN_PUBLISHING_HINT_NONE;
    }
    for (size_t i = 0; i < graph.problem_count; ++i)
    {
        const litryn_authored_origin out = graph.problems[i].left_out;
        if (graph.problems[i].hint != LITRYN_PUBLISHING_HINT_NONE &&
            out.source_entry == o.source_entry && out.start >= o.start &&
            out.start - o.start <= o.length && out.length <= o.length - (out.start - o.start))
        {
            return graph.problems[i].hint;
        }
    }
    return LITRYN_PUBLISHING_HINT_NONE;
}

/* A call refused for what the graph left out of it is that problem, which the graph lists:
 * `otherwise` when the graph left out nothing there. */
static litryn_publishing_hint left_out_hint(const coordinator *c, litryn_authored_origin o,
                                            litryn_publishing_hint otherwise)
{
    const litryn_publishing_hint hint = left_out_within(c->request->document.publishing, o);
    return hint != LITRYN_PUBLISHING_HINT_NONE ? hint : otherwise;
}

/* A realization refusal at an option or value: located there, as the problem its cause is. */
static litryn_result located_refusal(coordinator *c, litryn_authored_handle at)
{
    if (c->report.outcome != LITRYN_DOCUMENT_REALIZATION &&
        c->report.outcome != LITRYN_DOCUMENT_CONTEXT)
    {
        return LITRYN_OK;
    }
    const litryn_content_realize_report *x = &c->report.realization;
    const litryn_typography_outcome t = x->typography_outcome;
    litryn_publishing_hint hint = typography_hint(t);
    if (!t && !litryn_authored_handle_is_valid(at) && x->has_occurrence &&
        x->outcome == LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT &&
        x->subject.owner.domain == LITRYN_FLOW_AUTHORED)
    {
        /* Text whose flow refuses it where it stands (a `\\blankline` in a heading): at it. */
        at = x->subject.authored;
        hint = LITRYN_PUBLISHING_HINT_MISPLACED;
    }
    if (!litryn_authored_handle_is_valid(at))
    {
        /* What a call's Lua made, refused where its spelling was read: at the call. */
        litryn_assembly_call entry;
        if (!t || !c->report.realization.has_occurrence || !c->assembly ||
            litryn_content_assembly_call(c->assembly, c->report.realization.subject.call, &entry) !=
                LITRYN_OK)
        {
            return LITRYN_OK;
        }
        located(c, entry.whole, hint);
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    const litryn_authored_result *authored = c->request->document.authored;
    if (litryn_authored_result_node(authored, at, &n) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    /* A String holding bytes no UTF-8 holds is that value's error, at its first run (3380). */
    bool malformed = false;
    litryn_authored_origin run = {0};
    const litryn_result scanned = litryn_authored_string_malformed(c->request->document.source,
                                                                   c->request->document.source_id,
                                                                   authored, at, &malformed, &run);
    if (scanned != LITRYN_OK || malformed)
    {
        if (malformed)
        {
            located(c, run, LITRYN_PUBLISHING_HINT_MALFORMED_TEXT);
        }
        return scanned;
    }
    if (n.kind == LITRYN_AUTHORED_BINDING && t == LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE)
    {
        hint = LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION;
    }
    else if (n.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
    {
        hint = LITRYN_PUBLISHING_HINT_POSITIONAL;
    }
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        const litryn_result read = litryn_authored_result_origin(authored, at, i, &o);
        if (read != LITRYN_OK)
        {
            return read;
        }
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            located(c, o, left_out_hint(c, o, hint));
            return unknown_refused(c, o);
        }
    }
    return LITRYN_OK;
}

/* Assembly or realization refused because a \\lua island stands in story text or in a property
 * value: only the file root holds one. Located at the island, with the sentence a field's
 * misplaced island gets; found only on refusal, from the refused node. */
static litryn_result misplaced_lua(coordinator *c)
{
    const litryn_document_request *r = c->request;
    litryn_authored_handle from = litryn_authored_handle_null();
    if (c->report.outcome == LITRYN_DOCUMENT_ASSEMBLY &&
        c->report.assembly.outcome == LITRYN_ASSEMBLY_UNSUPPORTED)
    {
        from = c->report.assembly.subject;
    }
    else if (c->report.outcome == LITRYN_DOCUMENT_REALIZATION ||
             c->report.outcome == LITRYN_DOCUMENT_CONTEXT)
    {
        from = c->report.realization.authored_subject;
    }
    size_t visits = 0;
    litryn_authored_handle island;
    litryn_authored_node_info n;
    if (!litryn_authored_handle_is_valid(from))
    {
        return located_refusal(c, from);
    }
    if (!lua_below(r->document.authored, from, 0, &visits, &island))
    {
        return located_refusal(c, from);
    }
    if (litryn_authored_result_node(r->document.authored, island, &n) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        const litryn_result read =
            litryn_authored_result_origin(r->document.authored, island, i, &o);
        if (read != LITRYN_OK)
        {
            return read;
        }
        if (o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            located(c, o, LITRYN_PUBLISHING_HINT_NESTED_LUA);
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result prepare(coordinator *c, litryn_luajit_result **slot)
{
    litryn_luajit_command_request call;
    if (!operation_remaining(c, &call))
    {
        return LITRYN_OK;
    }
    const litryn_luajit_setup_request request = {.setup = call.setup,
                                                 .identity = c->request->identity,
                                                 .registrations = call.registrations,
                                                 .registry = call.registry,
                                                 .declared = call.declared};
    ++c->result->work.preparations;
    litryn_result s = litryn_luajit_prepare(c->allocator, &request, slot);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_luajit_view view;
    s = litryn_luajit_get(*slot, &view);
    if (s != LITRYN_OK)
    {
        return s;
    }
    account(c, &view);
    if (view.outcome != LITRYN_LUAJIT_PREPARED)
    {
        return runtime_refusal(c, &view, true);
    }
    return LITRYN_OK;
}

/* Whether a visual's canonical spelling (SCRIPTING "Visual results") writes its own `anchor:`
 * above, top or bottom: on lines of its own, a block, as one written so in text is. Only its own
 * options are read, not a body's; a quoted string is skipped whole. */
static bool block_anchored(const unsigned char *spelling, size_t length)
{
    size_t at = spelling && length && spelling[0] == '\\' ? 1 : length;
    while (at < length && spelling[at] != '(' && spelling[at] != '{')
    {
        ++at;
    }
    if (at == length || spelling[at] != '(')
    {
        return false;
    }
    size_t depth = 0;
    bool start = true;
    for (; at < length; ++at)
    {
        const unsigned char b = spelling[at];
        if (b == '"')
        {
            for (++at; at < length && spelling[at] != '"'; ++at)
            {
                at += spelling[at] == '\\';
            }
            start = false;
            continue;
        }
        if (b == '(' || b == '[')
        {
            start = ++depth == 1;
            continue;
        }
        if (b == ')' || b == ']')
        {
            if (--depth == 0)
            {
                return false;
            }
            continue;
        }
        if (depth == 1 && b == ',')
        {
            start = true;
            continue;
        }
        if (b == ' ')
        {
            continue;
        }
        if (depth == 1 && start && length - at > 7 && !memcmp(spelling + at, "anchor:", 7))
        {
            size_t word = at + 7;
            while (word < length && spelling[word] == ' ')
            {
                ++word;
            }
            static const char *const blocks[] = {"above", "top", "bottom"};
            for (size_t k = 0; k < 3; ++k)
            {
                const size_t n = strlen(blocks[k]);
                if (length - word > n && !memcmp(spelling + word, blocks[k], n) &&
                    (spelling[word + n] == ',' || spelling[word + n] == ')'))
                {
                    return true;
                }
            }
        }
        start = false;
    }
    return false;
}

/* Whether a call's result holds a block: a heading, list, figure or paragraph-scope style. Every
 * node of a finished value is reachable and unique, so this reads each once, in index order. */
static litryn_result holds_blocks(coordinator *c, const litryn_content_value *value, bool *out)
{
    *out = false;
    const litryn_content_handle root = litryn_content_root(value);
    for (size_t i = 0;; ++i)
    {
        if (c->result->work.binding_visits == c->request->limits.binding_visits)
        {
            (void)limit(c, LITRYN_DOCUMENT_LIMIT_BINDING);
            return LITRYN_OK;
        }
        ++c->result->work.binding_visits;
        litryn_content_node node;
        if (litryn_content_inspect(value, (litryn_content_handle){.owner = root.owner, .index = i},
                                   &node) != LITRYN_OK)
        {
            return LITRYN_OK; /* Past the last node. */
        }
        /* A figure in a page margin stands in its line, as a group there does (LANGUAGE §5). */
        litryn_content_setting anchor;
        const bool margin_figure =
            node.kind == LITRYN_CONTENT_FIGURE &&
            litryn_content_setting_find(value,
                                        (litryn_content_handle){.owner = root.owner, .index = i},
                                        "anchor", &anchor) &&
            ((anchor.text_length == 7 && !memcmp(anchor.text, "outside", 7)) ||
             (anchor.text_length == 6 && !memcmp(anchor.text, "inside", 6)));
        if (node.kind == LITRYN_CONTENT_HEADING || node.kind == LITRYN_CONTENT_LIST ||
            (node.kind == LITRYN_CONTENT_FIGURE && !margin_figure) ||
            node.kind == LITRYN_CONTENT_TABLE || node.kind == LITRYN_CONTENT_VERBATIM ||
            node.kind == LITRYN_CONTENT_EQUATION || node.kind == LITRYN_CONTENT_QUOTE ||
            node.kind == LITRYN_CONTENT_CONTENTS || node.kind == LITRYN_CONTENT_ENDNOTES ||
            (node.kind == LITRYN_CONTENT_STYLE && node.paragraph_style))
        {
            *out = true;
            return LITRYN_OK;
        }
        /* A visual anchored on lines of its own (a figure's picture is its figure's). */
        litryn_content_handle text;
        const unsigned char *spelling = NULL;
        size_t length = 0;
        if (node.kind == LITRYN_CONTENT_VISUAL &&
            litryn_content_child(value, (litryn_content_handle){.owner = root.owner, .index = i}, 0,
                                 &text) == LITRYN_OK &&
            litryn_content_bytes(value, text, &spelling, &length) == LITRYN_OK &&
            block_anchored(spelling, length))
        {
            *out = true;
            return LITRYN_OK;
        }
    }
}

static litryn_result evaluate_call(coordinator *c)
{
    litryn_luajit_command_request request;
    if (!operation_remaining(c, &request))
    {
        return LITRYN_OK;
    }
    /* Reserve the owner slot before entering Lua: no callback-local allocation
     * owns an exported result across a later failing vector growth. */
    litryn_luajit_result *empty = NULL;
    static const unsigned char ran = ANSWER_RAN;
    litryn_result s = litryn_vector_reserve(&c->result->answers, c->result->answers.length + 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_append(&c->result->calls, &empty, 1);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    (void)litryn_vector_append(&c->result->answers, &ran, 1); /* Reserved above. */
    litryn_luajit_result **slot =
        (litryn_luajit_result **)c->result->calls.data + c->result->calls.length - 1;
    ++c->result->work.replays;
    s = litryn_luajit_replay(
        c->allocator, &request,
        c->use ? c->result->library_prepared[c->use_index] : c->result->prepared, slot);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_luajit_view v;
    s = litryn_luajit_get(*slot, &v);
    if (s != LITRYN_OK)
    {
        return s;
    }
    account(c, &v);
    if (v.outcome != LITRYN_LUAJIT_EVALUATED)
    {
        return runtime_refusal(c, &v, false);
    }
    if (c->returns == LITRYN_COMMAND_RETURNS_INLINE)
    {
        bool blocks = false;
        s = holds_blocks(c, v.content, &blocks);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (blocks)
        {
            /* A result of another kind than declared is an error at the call (§9a). */
            static const char message[] =
                "This command returns inline text, but its result holds a heading, list, "
                "figure, \\block or an object anchored above, top or bottom; declare returns: "
                "blocks";
            c->report.outcome = LITRYN_DOCUMENT_CALL;
            said(c, message);
            return LITRYN_OK;
        }
    }
    c->bindings.length = 0;
    for (size_t i = 0; i < litryn_command_binding_count(v.invocation.binding.result); ++i)
    {
        if (c->result->work.binding_visits == c->request->limits.binding_visits)
        {
            (void)limit(c, LITRYN_DOCUMENT_LIMIT_BINDING);
            return LITRYN_OK;
        }
        ++c->result->work.binding_visits;
        litryn_command_field f;
        litryn_command_input input;
        s = litryn_command_binding_input(v.invocation.binding.result, i, &f, &input);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (f.type != LITRYN_COMMAND_CONTENT || input.presence == LITRYN_COMMAND_ABSENT)
        {
            continue;
        }
        const litryn_content_binding b = {.source = c->request->document.source,
                                          .authored = c->request->document.authored,
                                          .reference = input.value.as.content};
        s = litryn_vector_append(&c->bindings, &b, 1);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return litryn_content_assembly_supply(c->assembly, v.content, request.identity,
                                          c->bindings.data, c->bindings.length);
}

/* Keeps a stand-in answering the call assembly asks for, owned by the result, in call order: a
 * problem's (`problem`) or a needs-trust one. */
static litryn_result keep_stand_in(coordinator *c, litryn_content_value *value, bool problem)
{
    const unsigned char stand_in = problem ? ANSWER_PROBLEM : ANSWER_STAND_IN;
    litryn_result s = litryn_vector_reserve(&c->result->answers, c->result->answers.length + 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_append(&c->result->stand_ins, &value, 1);
    }
    if (s == LITRYN_OK)
    {
        (void)litryn_vector_append(&c->result->answers, &stand_in, 1); /* Reserved above. */
    }
    return s;
}

/* Untrusted (LANGUAGE §9): the call shows as generated Content marked as needing trust, with
 * its source exactly as written, of the kind it declares: inline, a strong "Needs trust" and the
 * call as `\\verb`; blocks, that label's paragraph and the call as `\\verbatim`. Built natively:
 * generated text, so nothing in it takes a caret, and no input is forwarded. */
static litryn_result stand_in(coordinator *c)
{
    const litryn_document_request *r = c->request;
    const litryn_authored_result *authored = r->document.authored;
    litryn_authored_node_info info;
    litryn_result s = litryn_authored_result_node(authored, c->report.invocation, &info);
    litryn_authored_origin whole = {0};
    bool found = false;
    for (size_t i = 0; s == LITRYN_OK && i < info.origin_count && !found; ++i)
    {
        s = litryn_authored_result_origin(authored, c->report.invocation, i, &whole);
        found = s == LITRYN_OK && whole.role == LITRYN_AUTHORED_ORIGIN_WHOLE;
    }
    if (s != LITRYN_OK || !found || !whole.length)
    {
        return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *bytes = NULL;
    s = litryn_allocate(c->allocator, whole.length, 1, (void **)&bytes);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_authored_result_copy_origin(authored, &whole, r->document.source_id,
                                           r->document.source, bytes);
    /* Its provenance names the call as a Lua call's does (whole, name, the one definition), so
     * the editor shows its source; no Lua generator and no binding: it reads no input. */
    litryn_authored_construct_info construct;
    size_t segments = 0;
    litryn_authored_origin name = whole;
    if (s == LITRYN_OK)
    {
        s = litryn_authored_result_construct(authored, c->report.invocation, &construct);
    }
    if (s == LITRYN_OK && construct.has_name)
    {
        s = litryn_authored_result_name_segment_count(authored, construct.name, &segments);
    }
    if (s == LITRYN_OK && segments)
    {
        s = litryn_authored_result_name_segment(authored, construct.name, segments - 1, &name);
    }
    if (s == LITRYN_OK && (name.start < whole.start || name.start - whole.start > whole.length ||
                           name.length > whole.length - (name.start - whole.start)))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT; /* A call's name lies inside the call. */
    }
    const size_t identity = c->result->answers.length + 1;
    const litryn_content_definition definition = {
        .name = s == LITRYN_OK ? bytes + (name.start - whole.start) : NULL,
        .name_length = name.length,
        .ordinal = 0};
    const litryn_content_command provenance = {.identity = identity,
                                               .invocation = c->report.invocation,
                                               .whole = whole,
                                               .name = name,
                                               .header = whole,
                                               .definitions = &definition,
                                               .definition_count = 1};
    litryn_content_builder *builder = NULL;
    const litryn_content_generator generator = {.identity = r->identity,
                                                .source_id = r->document.source_id,
                                                .revision = r->revision,
                                                .source_length = r->source_length,
                                                .site = c->report.invocation,
                                                .whole = whole,
                                                .payload = whole};
    if (s == LITRYN_OK)
    {
        s = litryn_content_builder_create(c->allocator, r->operation.content, generator, &builder);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_content_builder_command(builder, &provenance);
    }
    static const char label[] = "Needs trust";
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_content_handle text, strong, gap, source, call, parts[3];
    const litryn_content_setting literal = LITRYN_CONTENT_STAND_IN;
    const bool blocks = c->returns == LITRYN_COMMAND_RETURNS_BLOCKS;
#define BUILT(call) \
    (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT && ((s = (call)) == LITRYN_OK))
    if (BUILT(litryn_content_text(builder, (const unsigned char *)label, sizeof(label) - 1,
                                  &outcome, &text)) &&
        BUILT(litryn_content_presentation(builder, LITRYN_CONTENT_STRONG, text, NULL, 0, &outcome,
                                          &strong)) &&
        BUILT(litryn_content_text(builder, (const unsigned char *)" ", 1, &outcome, &gap)) &&
        BUILT(litryn_content_text(builder, bytes, whole.length, &outcome, &source)) &&
        BUILT(litryn_content_native(builder, blocks ? LITRYN_CONTENT_VERBATIM : LITRYN_CONTENT_VERB,
                                    &source, 1, &literal, 1, &outcome, &call)))
    {
        parts[0] = strong;
        parts[1] = blocks ? call : gap;
        parts[2] = call;
        litryn_content_handle root;
        litryn_content_value *value = NULL;
        if (BUILT(litryn_content_sequence(builder, parts, blocks ? 2 : 3, &outcome, &root)) &&
            BUILT(litryn_content_finish(builder, root, &outcome, &value)))
        {
            s = keep_stand_in(c, value, false);
            if (s != LITRYN_OK)
            {
                litryn_content_destroy(value);
            }
            else
            {
                s = litryn_content_assembly_supply(c->assembly, value, identity, NULL, 0);
            }
        }
    }
#undef BUILT
    litryn_content_builder_destroy(builder);
    litryn_deallocate(c->allocator, bytes, whole.length, 1);
    if (s == LITRYN_OK && outcome != LITRYN_CONTENT_BUILT)
    {
        /* The stand-in met a Content limit the call's own result would have met too. */
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_GRAPH);
    }
    return s;
}

/* A problem in text (LANGUAGE "Problems and their stand-ins"): an invalid region, a construct
 * carrying an issue of its own, or a call to no command. It stands as its source bytes, a line
 * break or tab read as a space, set as `\\verb` text in a problem mark (the problem colour,
 * underlined). Built natively as a needs-trust stand-in is: generated text, so nothing in it takes
 * a caret, and its provenance names the problem's whole source. */
/* A stand-in's bytes as the text it shows: each run of them no UTF-8 holds one U+FFFD, as
 * authored text shows one (LANGUAGE "Problems and their stand-ins"). *bytes, `*length` long, is
 * replaced when it holds one. */
static litryn_result replaced_runs(litryn_allocator a, unsigned char **bytes, size_t *length)
{
    const unsigned char *from = *bytes;
    size_t runs = 0, kept = 0;
    for (size_t at = 0; at < *length;)
    {
        const size_t scalar = litryn_utf8_scalar_at(from + at, *length - at);
        const size_t run = scalar ? 0 : litryn_utf8_malformed_at(from + at, *length - at);
        runs += run != 0;
        kept += scalar;
        at += scalar ? scalar : run;
    }
    if (!runs)
    {
        return LITRYN_OK;
    }
    if (runs > (SIZE_MAX - kept) / 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    unsigned char *to = NULL;
    const litryn_result s = litryn_allocate(a, kept + runs * 3, 1, (void **)&to);
    if (s != LITRYN_OK)
    {
        return s;
    }
    size_t made = 0;
    for (size_t at = 0; at < *length;)
    {
        const size_t scalar = litryn_utf8_scalar_at(from + at, *length - at);
        if (scalar)
        {
            memcpy(to + made, from + at, scalar);
            made += scalar;
            at += scalar;
            continue;
        }
        static const unsigned char replacement[3] = {0xefu, 0xbfu, 0xbdu};
        memcpy(to + made, replacement, sizeof(replacement));
        made += sizeof(replacement);
        at += litryn_utf8_malformed_at(from + at, *length - at);
    }
    litryn_deallocate(a, *bytes, *length, 1);
    *bytes = to;
    *length = made;
    return LITRYN_OK;
}

static litryn_result problem_stand_in(coordinator *c)
{
    const litryn_document_request *r = c->request;
    const litryn_authored_result *authored = r->document.authored;
    litryn_authored_node_info info;
    litryn_result s = litryn_authored_result_node(authored, c->report.invocation, &info);
    litryn_authored_origin whole = {0};
    bool found = false;
    for (size_t i = 0; s == LITRYN_OK && i < info.origin_count && !found; ++i)
    {
        s = litryn_authored_result_origin(authored, c->report.invocation, i, &whole);
        found = s == LITRYN_OK && whole.role == LITRYN_AUTHORED_ORIGIN_WHOLE;
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (!found)
    {
        whole = (litryn_authored_origin){.role = LITRYN_AUTHORED_ORIGIN_WHOLE};
    }
    /* A missing node owns no bytes: it stands as nothing, its problem marked by its syntax. */
    const size_t length = whole.length;
    unsigned char *bytes = NULL;
    if (length)
    {
        s = litryn_allocate(c->allocator, length, 1, (void **)&bytes);
        if (s == LITRYN_OK)
        {
            s = litryn_authored_result_copy_origin(authored, &whole, r->document.source_id,
                                                   r->document.source, bytes);
        }
        for (size_t i = 0; s == LITRYN_OK && i < length; ++i)
        {
            if (bytes[i] == '\n' || bytes[i] == '\r' || bytes[i] == '\t')
            {
                bytes[i] = ' ';
            }
        }
    }
    size_t shown = length;
    if (s == LITRYN_OK && length)
    {
        s = replaced_runs(c->allocator, &bytes, &shown);
    }
    const bool standing =
        r->document.stand_in && c->report.invocation.index < r->document.stand_in_count &&
        (r->document.stand_in[c->report.invocation.index] & LITRYN_CONTENT_STAND_IN_CALL);
    if (s == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
        !(info.flags & LITRYN_AUTHORED_NODE_HAS_ISSUES) && !standing)
    {
        /* A call to no command is found here, by evaluation alone: the document's meaning lists
         * it, as it lists a reference with no target, and so does the result, for text no
         * story's index reaches. Syntax and lowering name the rest. The label is its name. */
        litryn_semantic_issue issue = {.kind = LITRYN_SEMANTIC_UNKNOWN_COMMAND, .origin = whole};
        size_t name = length && bytes[0] == '\\' ? 1 : 0;
        while (name < length &&
               (bytes[name] == '-' || bytes[name] == '_' || bytes[name] == '.' ||
                bytes[name] >= 0x80 || (bytes[name] >= '0' && bytes[name] <= '9') ||
                ((bytes[name] | 0x20) >= 'a' && (bytes[name] | 0x20) <= 'z')))
        {
            ++name;
        }
        /* A page where no page can stand is that problem (3422), not a name to correct. */
        if ((name == 5 && !memcmp(bytes, "\\page", 5)) ||
            (name == 7 && !memcmp(bytes, "\\spread", 7)))
        {
            issue.code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_PAGE_PLACE;
        }
        s = litryn_held_text_hold(&c->result->names, bytes, name, &issue.label);
        if (s == LITRYN_OK)
        {
            s = litryn_vector_append(&c->result->unknown, &issue, 1);
        }
        if (s == LITRYN_OK && c->pass)
        {
            s = litryn_semantic_index_hold(c->pass->out, issue.label, name, &issue.label);
        }
        if (s == LITRYN_OK && c->pass)
        {
            s = litryn_vector_append(&c->pass->out->issues, &issue, 1);
        }
    }
    /* Its provenance names the problem as a call's names its command (whole, name, one
     * definition), so the editor shows its source; it reads no input. */
    static const unsigned char unnamed[] = "problem";
    const size_t identity = c->result->answers.length + 1;
    const litryn_content_definition definition = {.name = length ? bytes : unnamed,
                                                  .name_length =
                                                      length ? length : sizeof(unnamed) - 1,
                                                  .ordinal = 0};
    const litryn_content_command provenance = {.identity = identity,
                                               .invocation = c->report.invocation,
                                               .whole = whole,
                                               .name = whole,
                                               .header = whole,
                                               .definitions = &definition,
                                               .definition_count = 1};
    litryn_content_builder *builder = NULL;
    const litryn_content_generator generator = {.identity = r->identity,
                                                .source_id = r->document.source_id,
                                                .revision = r->revision,
                                                .source_length = r->source_length,
                                                .site = c->report.invocation,
                                                .whole = whole,
                                                .payload = whole};
    if (s == LITRYN_OK)
    {
        s = litryn_content_builder_create(c->allocator, r->operation.content, generator, &builder);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_content_builder_command(builder, &provenance);
    }
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    const litryn_content_setting literal = LITRYN_CONTENT_STAND_IN;
    litryn_content_handle text, root;
    litryn_content_value *value = NULL;
#define BUILT(call) \
    (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT && ((s = (call)) == LITRYN_OK))
    if (length ? BUILT(litryn_content_text(builder, bytes, shown, &outcome, &text)) &&
                     BUILT(litryn_content_native(builder, LITRYN_CONTENT_VERB, &text, 1, &literal,
                                                 1, &outcome, &root))
               : BUILT(litryn_content_sequence(builder, NULL, 0, &outcome, &root)))
    {
        if (BUILT(litryn_content_finish(builder, root, &outcome, &value)))
        {
            s = keep_stand_in(c, value, true);
            c->result->problems += s == LITRYN_OK;
            if (s != LITRYN_OK)
            {
                litryn_content_destroy(value);
            }
            else
            {
                s = litryn_content_assembly_supply(c->assembly, value, identity, NULL, 0);
            }
        }
    }
#undef BUILT
    litryn_content_builder_destroy(builder);
    if (bytes)
    {
        litryn_deallocate(c->allocator, bytes, shown, 1);
    }
    if (s == LITRYN_OK && outcome != LITRYN_CONTENT_BUILT)
    {
        /* The stand-in met a Content limit its bytes as text would have met too. */
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_GRAPH);
    }
    return s;
}

/* Whether the reached call's body, if any, is one paragraph: no blank line and no second
 * paragraph in it. */
static litryn_result inline_body(coordinator *c, bool *one)
{
    const litryn_authored_result *authored = c->request->document.authored;
    litryn_authored_node_info call;
    litryn_result s = litryn_authored_result_node(authored, c->report.invocation, &call);
    for (size_t i = 0; s == LITRYN_OK && i < call.entry_count; ++i)
    {
        litryn_authored_entry entry;
        s = litryn_authored_result_entry(authored, c->report.invocation, i, &entry);
        if (s != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info body;
        s = litryn_authored_result_node(authored, entry.target, &body);
        size_t paragraphs = 0;
        for (size_t k = 0; s == LITRYN_OK && k < body.child_count; ++k)
        {
            litryn_authored_handle child;
            litryn_authored_node_info n;
            s = litryn_authored_result_child(authored, entry.target, k, &child);
            if (s == LITRYN_OK)
            {
                s = litryn_authored_result_node(authored, child, &n);
            }
            if (s == LITRYN_OK && (n.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
                                   (n.kind == LITRYN_AUTHORED_PARAGRAPH && ++paragraphs > 1)))
            {
                *one = false;
                return LITRYN_OK;
            }
        }
    }
    return s;
}

/* Whether child `i` of `parent` is whitespace text. */
static litryn_result blank_text(const litryn_authored_result *authored,
                                litryn_authored_handle child, bool *blank)
{
    litryn_authored_node_info n;
    litryn_result s = litryn_authored_result_node(authored, child, &n);
    *blank = false;
    if (s != LITRYN_OK || n.kind != LITRYN_AUTHORED_TEXT)
    {
        return s;
    }
    size_t fragments = 0;
    s = litryn_authored_result_text_fragment_count(authored, child, &fragments);
    for (size_t f = 0; s == LITRYN_OK && f < fragments; ++f)
    {
        litryn_authored_text_fragment fragment;
        s = litryn_authored_result_text_fragment(authored, child, f, &fragment);
        if (s == LITRYN_OK && fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE &&
            fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
        {
            return LITRYN_OK;
        }
    }
    *blank = s == LITRYN_OK;
    return s;
}

/* Whether the reached call stands on its own lines. Lowering places such a call directly in its
 * Content, between paragraphs; in a paragraph it stands alone only beside whitespace. A call
 * inside generated Content is placed by what generated it. */
static litryn_result stands_alone(coordinator *c, bool *alone)
{
    const litryn_authored_result *authored = c->request->document.authored;
    /* `parent` is an occurrence; events also hold spaces and separators, so its entry is at
     * that index or later. */
    litryn_assembly_event parent;
    litryn_result s = LITRYN_OK;
    for (size_t i = c->report.assembly.parent;; ++i)
    {
        s = litryn_content_assembly_event(c->assembly, i, &parent);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (parent.kind == LITRYN_ASSEMBLY_ENTER && parent.occurrence == c->report.assembly.parent)
        {
            break;
        }
    }
    *alone = !parent.authored;
    if (!parent.authored)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    s = litryn_authored_result_node(authored, parent.node, &info);
    if (s != LITRYN_OK || info.kind == LITRYN_AUTHORED_CONTENT)
    {
        *alone = s == LITRYN_OK;
        return s;
    }
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        return LITRYN_OK;
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        s = litryn_authored_result_child(authored, parent.node, i, &child);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (litryn_authored_handle_equal(child, c->report.invocation))
        {
            continue;
        }
        bool blank = false;
        s = blank_text(authored, child, &blank);
        if (s != LITRYN_OK || !blank)
        {
            return s;
        }
    }
    *alone = true;
    return LITRYN_OK;
}

/* Routes the reached invocation to its owner. `\\note` is the document's; `\\house.note` is
 * the library the document declared as `house`, and only that one: nothing falls through. */
/* Whether the call's last name segment declares a value: command in this manifest. */
static litryn_result value_command(const coordinator *c, const litryn_command_manifest *manifest,
                                   litryn_authored_name name, size_t segments, bool *out,
                                   litryn_command_returns *returns, litryn_command_takes *takes,
                                   bool *found)
{
    *found = false;
    const litryn_document_request *r = c->request;
    litryn_authored_origin last;
    litryn_result s =
        litryn_authored_result_name_segment(r->document.authored, name, segments - 1, &last);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_spelling spelled;
    litryn_spelling_init(&spelled, c->result->allocator);
    char *bytes = NULL;
    s = litryn_spelling_extend(&spelled, last.length, &bytes);
    if (s == LITRYN_OK)
    {
        s = litryn_authored_result_copy_origin(r->document.authored, &last, r->document.source_id,
                                               r->document.source, bytes);
    }
    const size_t at =
        s == LITRYN_OK ? litryn_command_manifest_find(
                             manifest, (litryn_command_bytes){(const unsigned char *)spelled.bytes,
                                                              spelled.length})
                       : SIZE_MAX;
    litryn_spelling_destroy(&spelled);
    litryn_command_manifest_entry entry;
    if (at != SIZE_MAX && litryn_command_manifest_entry_at(manifest, at, &entry) == LITRYN_OK)
    {
        *out = !entry.has_body;
        *returns = entry.returns;
        *takes = entry.takes;
        *found = entry.has_body;
    }
    return s;
}

/* `value` reports a value: command, which stands in option values and never in text. */
static litryn_result route_call(coordinator *c, bool *known, bool *value,
                                litryn_command_returns *returns, litryn_command_takes *takes)
{
    const litryn_document_request *r = c->request;
    c->use = NULL;
    *value = false;
    *known = c->result->prepared != NULL;
    litryn_authored_construct_info construct;
    size_t segments;
    litryn_result s =
        litryn_authored_result_construct(r->document.authored, c->report.invocation, &construct);
    if (s == LITRYN_OK)
    {
        s = litryn_authored_result_name_segment_count(r->document.authored, construct.name,
                                                      &segments);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    bool found = false;
    /* `\\note` in a library's artwork is that library's, as `\\house.note` is (LANGUAGE §7). */
    litryn_authored_origin qualifier = {0};
    s = segments ? litryn_authored_result_name_segment(r->document.authored, construct.name, 0,
                                                       &qualifier)
                 : LITRYN_OK;
    const char *in_library = s == LITRYN_OK && segments == 1 && r->document.publishing
                                 ? litryn_publishing_library_at(r->document.publishing, qualifier)
                                 : NULL;
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (segments == 1 && !in_library)
    {
        s = value_command(c, c->declared, construct.name, segments, value, returns, takes, &found);
        /* A call is known by its declaration alone (untrusted, nothing is prepared): a name no
         * \\command declares is an unknown command, decided before any Lua runs. */
        *known = found && (r->untrusted || *known);
        return s;
    }
    *known = false;
    litryn_publishing_view graph = {0};
    if ((segments != 2 && !in_library) || !r->document.publishing)
    {
        return LITRYN_OK;
    }
    s = litryn_publishing_get(r->document.publishing, &graph);
    if (s != LITRYN_OK)
    {
        return s;
    }
    c->qualified = !in_library;
    /* The library's name whole, however long: the qualifier written, else the artwork's. */
    size_t named = SIZE_MAX;
    for (size_t i = 0; i < graph.use_count && named == SIZE_MAX; ++i)
    {
        const size_t length = strlen(graph.uses[i].library);
        bool same = false;
        if (in_library)
        {
            same = !strcmp(graph.uses[i].library, in_library);
        }
        else if (length == qualifier.length)
        {
            litryn_spelling spelled;
            litryn_spelling_init(&spelled, c->result->allocator);
            char *at = NULL;
            s = litryn_spelling_extend(&spelled, length, &at);
            s = s == LITRYN_OK
                    ? litryn_authored_result_copy_origin(r->document.authored, &qualifier,
                                                         r->document.source_id, r->document.source,
                                                         at)
                    : s;
            same = s == LITRYN_OK && !memcmp(spelled.bytes, graph.uses[i].library, length);
            litryn_spelling_destroy(&spelled);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
        named = same ? i : named;
    }
    if (named < graph.use_count)
    {
        const size_t i = named;
        const litryn_library_view library = litryn_library_module_view(graph.uses[i].module);
        s = value_command(c, library.manifest, construct.name, segments, value, returns, takes,
                          &found);
        if (s != LITRYN_OK || *value)
        {
            return s;
        }
        if (r->untrusted)
        {
            /* Nothing of the library runs: its setup is never prepared. */
            c->use = &graph.uses[i];
            c->use_index = i;
            *known = found;
            return LITRYN_OK;
        }
        /* A library with neither helpers nor Lua commands has nothing to call, and a name its
         * `\\command`s do not declare is an unknown command, before any of its Lua runs. */
        if (!found || (!litryn_authored_handle_is_valid(library.setup) &&
                       !litryn_command_manifest_has_lua(library.manifest)))
        {
            return LITRYN_OK;
        }
        litryn_document_result *result = c->result;
        if (!result->library_prepared && graph.use_count)
        {
            if (graph.use_count > SIZE_MAX / sizeof(*result->library_prepared))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            s = litryn_allocate(
                result->allocator, graph.use_count * sizeof(*result->library_prepared),
                _Alignof(litryn_luajit_result *), (void **)&result->library_prepared);
            if (s != LITRYN_OK)
            {
                return s;
            }
            memset(result->library_prepared, 0,
                   graph.use_count * sizeof(*result->library_prepared));
            result->library_prepared_count = graph.use_count;
        }
        if (i >= result->library_prepared_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        c->use = &graph.uses[i];
        c->use_index = i;
        *known = true;
        if (!c->result->library_prepared[i])
        {
            s = prepare(c, &c->result->library_prepared[i]);
        }
        return s;
    }
    return s;
}

/* Literal text under a generated node, for title references only. */
static litryn_result native_title(coordinator *c, const litryn_content_value *value,
                                  litryn_content_handle handle, unsigned depth,
                                  litryn_vector *title, litryn_authored_origin *first)
{
    litryn_content_node node;
    litryn_result s = litryn_content_inspect(value, handle, &node);
    if (s != LITRYN_OK || depth > LITRYN_SEMANTIC_MAX_DEPTH)
    {
        return s;
    }
    if (node.kind == LITRYN_CONTENT_TEXT)
    {
        const unsigned char *bytes;
        size_t count;
        s = litryn_content_bytes(value, handle, &bytes, &count);
        if (s == LITRYN_OK)
        {
            s = litryn_semantic_title_append(title, (const char *)bytes, count);
        }
        return s;
    }
    if (node.kind == LITRYN_CONTENT_VISUAL)
    {
        return s; /* A figure's picture: its spelling is no title. */
    }
    if (node.kind == LITRYN_CONTENT_MATH && node.child_count == 1)
    {
        /* Its notation, marked, as an authored title holds `\\( … \\)` (LANGUAGE §12). */
        litryn_content_handle text;
        const unsigned char *bytes;
        size_t count;
        s = litryn_content_child(value, handle, 0, &text);
        if (s == LITRYN_OK)
        {
            s = litryn_content_bytes(value, text, &bytes, &count);
        }
        if (s == LITRYN_OK)
        {
            s = litryn_semantic_title_append_math(title, (const char *)bytes, count);
        }
        return s;
    }
    if (node.kind == LITRYN_CONTENT_AUTHORED || node.kind == LITRYN_CONTENT_FORWARD)
    {
        const litryn_content_document_context *d = &c->request->document;
        return litryn_semantic_title(d->source, d->source_id, d->authored, node.reference.content,
                                     title, first);
    }
    for (size_t i = 0; s == LITRYN_OK && i < node.child_count; ++i)
    {
        litryn_content_handle child;
        s = litryn_content_child(value, handle, i, &child);
        if (s == LITRYN_OK)
        {
            s = native_title(c, value, child, depth + 1, title, first);
        }
    }
    return s;
}

static litryn_result collect_generated(coordinator *c, const litryn_assembly_event *e)
{
    semantic_pass *pass = c->pass;
    if (e->collected)
    {
        return LITRYN_OK; /* A note's body, entered again: its entry is its mark's. */
    }
    litryn_assembly_call value_call, calling;
    litryn_result s = litryn_content_assembly_call(c->assembly, e->value, &value_call);
    if (s == LITRYN_OK)
    {
        s = litryn_content_assembly_call(c->assembly, e->call, &calling);
    }
    litryn_content_node node;
    if (s == LITRYN_OK)
    {
        s = litryn_content_inspect(value_call.value, e->native, &node);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_content_setting found;
    const litryn_content_value *v = value_call.value;
    if (node.kind == LITRYN_CONTENT_VISUAL)
    {
        /* A visual Lua made, which the graph draws (LANGUAGE §5, §9): in text, or as the
         * figure's picture just entered. */
        litryn_content_handle text;
        const unsigned char *bytes = NULL;
        size_t length = 0;
        s = litryn_content_child(v, e->native, 0, &text);
        if (s == LITRYN_OK)
        {
            s = litryn_content_bytes(v, text, &bytes, &length);
        }
        const picture_record record = {.offset = pass->spelled->length,
                                       .length = length,
                                       .call = calling.whole,
                                       .in_text = pass->figure_picture.owner != e->native.owner ||
                                                  pass->figure_picture.index != e->native.index};
        if (s == LITRYN_OK && length)
        {
            s = litryn_vector_append(pass->spelled, bytes, length);
        }
        return s == LITRYN_OK ? litryn_vector_append(pass->pictures, &record, 1) : s;
    }
    bool pictureless = node.kind == LITRYN_CONTENT_FIGURE;
    for (size_t i = 0; node.kind == LITRYN_CONTENT_FIGURE && s == LITRYN_OK && i < node.child_count;
         ++i)
    {
        litryn_content_handle child;
        litryn_content_node part;
        s = litryn_content_child(v, e->native, i, &child);
        if (s == LITRYN_OK)
        {
            s = litryn_content_inspect(v, child, &part);
        }
        if (s == LITRYN_OK && part.kind == LITRYN_CONTENT_VISUAL)
        {
            pictureless = false;
            pass->figure_picture = child;
        }
    }
    if (node.kind == LITRYN_CONTENT_REF || node.kind == LITRYN_CONTENT_LINK)
    {
        litryn_semantic_reference r = {.origin = calling.whole,
                                       .target = calling.whole,
                                       .story = pass->story,
                                       .generated = true,
                                       .link = node.kind == LITRYN_CONTENT_LINK};
        /* A link's `to` is an id, or an address when it is a String. */
        if (litryn_content_setting_find(v, e->native, "target", &found) &&
            found.kind != LITRYN_CONTENT_SETTING_STRING)
        {
            const litryn_result held = litryn_semantic_index_hold(
                pass->out, (const char *)found.text, found.text_length, &r.label);
            if (held != LITRYN_OK)
            {
                return held;
            }
        }
        else
        {
            r.url = true;
            r.label = "";
        }
        /* A generated `\\ref` reads what a written one does: its target's number for a label,
         * number or label-title, its title for a title or label-title (LANGUAGE §8 "\ref"). */
        if (node.kind == LITRYN_CONTENT_REF)
        {
            const bool shown = litryn_content_setting_find(v, e->native, "show", &found);
            const bool both =
                shown && found.text_length == 11 && !memcmp(found.text, "label-title", 11);
            r.numbered = !shown || both ||
                         (found.text_length == 5 && !memcmp(found.text, "label", 5)) ||
                         (found.text_length == 6 && !memcmp(found.text, "number", 6));
            r.titled = both || (shown && found.text_length == 5 && !memcmp(found.text, "title", 5));
        }
        return litryn_vector_append(&pass->out->references, &r, 1);
    }
    if (node.kind == LITRYN_CONTENT_ENDNOTES)
    {
        const litryn_semantic_entry entry = {.kind = LITRYN_SEMANTIC_ENDNOTES,
                                             .node = litryn_authored_handle_null(),
                                             .origin = calling.whole,
                                             .story = pass->story,
                                             .reading = pass->reading,
                                             .non_printing = pass->non_printing,
                                             .generated = true,
                                             .occurrence = e->occurrence};
        return litryn_semantic_index_add(pass->out, &entry);
    }
    const bool note = node.kind == LITRYN_CONTENT_FOOTNOTE || node.kind == LITRYN_CONTENT_ENDNOTE;
    if (node.kind != LITRYN_CONTENT_HEADING && node.kind != LITRYN_CONTENT_FIGURE &&
        node.kind != LITRYN_CONTENT_CAPTION && node.kind != LITRYN_CONTENT_TABLE &&
        node.kind != LITRYN_CONTENT_EQUATION && !note)
    {
        return LITRYN_OK;
    }
    const bool heading = node.kind == LITRYN_CONTENT_HEADING;
    const bool table = node.kind == LITRYN_CONTENT_TABLE;
    /* An equation counts among the authored ones, in logical order, and has no title. */
    const bool equation = node.kind == LITRYN_CONTENT_EQUATION;
    litryn_semantic_entry entry = {
        .kind = heading                              ? LITRYN_SEMANTIC_HEADING
                : table                              ? LITRYN_SEMANTIC_TABLE
                : equation                           ? LITRYN_SEMANTIC_EQUATION
                : note                               ? LITRYN_SEMANTIC_NOTE
                : node.kind == LITRYN_CONTENT_FIGURE ? LITRYN_SEMANTIC_FIGURE
                                                     : LITRYN_SEMANTIC_CAPTION,
        /* Generated headings, tables and figures are listed, as in source. */
        .listed = heading || table || node.kind == LITRYN_CONTENT_FIGURE,
        .pictureless = pictureless,
        .node = litryn_authored_handle_null(),
        .origin = calling.whole,
        .story = pass->story,
        /* A note's level is its kind: 1 a footnote, 2 an endnote. */
        .level = note ? (node.kind == LITRYN_CONTENT_FOOTNOTE ? 1u : 2u) : node.heading_level,
        .reading = pass->reading,
        .non_printing = pass->non_printing,
        .generated = true,
        .occurrence = e->occurrence};
    /* Its own `numbering:` and `start:`; the finishing pass numbers it (LANGUAGE §8). */
    if (litryn_content_setting_find(v, e->native, "numbering", &found) &&
        !litryn_semantic_numbering_read((const char *)found.text, found.text_length,
                                        found.kind == LITRYN_CONTENT_SETTING_STRING,
                                        &entry.numbering))
    {
        entry.numbering = (litryn_semantic_numbering){0};
    }
    /* A format is held whole in the index's text, however long. */
    s = litryn_semantic_index_hold(pass->out, entry.numbering.format, entry.numbering.length,
                                   &entry.numbering.format);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (litryn_content_setting_find(v, e->native, "start", &found) &&
        found.quantity.kind == LITRYN_QUANTITY_SCALAR && !found.quantity.as.scalar.negative &&
        found.quantity.as.scalar.denominator == 1 && found.quantity.as.scalar.numerator >= 1 &&
        found.quantity.as.scalar.numerator <= UINT_MAX)
    {
        entry.start = (unsigned)found.quantity.as.scalar.numerator;
    }
    entry.label = entry.style = entry.figure_kind = "";
    if (litryn_content_setting_find(v, e->native, "id", &found))
    {
        s = litryn_semantic_index_hold(pass->out, (const char *)found.text, found.text_length,
                                       &entry.label);
    }
    const bool figure = node.kind == LITRYN_CONTENT_FIGURE;
    if (s == LITRYN_OK && (table || equation || note || figure) &&
        litryn_content_setting_find(v, e->native, "style", &found))
    {
        /* For its `for: \\table`, `for: \\equation` or `for: \\figure` counter. */
        s = litryn_semantic_index_hold(pass->out, (const char *)found.text, found.text_length,
                                       &entry.style);
    }
    if (s == LITRYN_OK && figure && litryn_content_setting_find(v, e->native, "kind", &found) &&
        !(found.text_length == 6 && !memcmp(found.text, "figure", 6)))
    {
        /* Its kind counts apart (LANGUAGE §8); `figure` is the default kind written out. */
        s = litryn_semantic_index_hold(pass->out, (const char *)found.text, found.text_length,
                                       &entry.figure_kind);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_vector title;
    s = litryn_vector_init(&title, c->allocator, 1, 1);
    if (s != LITRYN_OK)
    {
        return s;
    }
    /* A table's title is its caption's (LANGUAGE §8). */
    for (size_t i = 0; table && s == LITRYN_OK && i < node.child_count; ++i)
    {
        litryn_content_handle child;
        litryn_content_node caption;
        s = litryn_content_child(v, e->native, i, &child);
        if (s == LITRYN_OK)
        {
            s = litryn_content_inspect(v, child, &caption);
        }
        if (s == LITRYN_OK && caption.kind == LITRYN_CONTENT_CAPTION)
        {
            s = native_title(c, v, child, 0, &title, &entry.text_origin);
        }
    }
    if (!table && !equation && !note && node.kind != LITRYN_CONTENT_CAPTION)
    {
        s = native_title(c, v, e->native, 0, &title, &entry.text_origin);
    }
    litryn_semantic_title_trim(&title);
    if (s == LITRYN_OK)
    {
        s = litryn_semantic_index_hold(pass->out, title.data, title.length, &entry.title);
    }
    litryn_vector_destroy(&title);
    return s == LITRYN_OK ? litryn_vector_append(&pass->out->entries, &entry, 1) : s;
}

/* The assembly's events are the order output actually has: an input a callback omitted is absent,
 * and one it moved counts where it landed. */
static litryn_result collect_story(coordinator *c)
{
    semantic_pass *pass = c->pass;
    const litryn_content_document_context *d = &c->request->document;
    const litryn_semantic_entry *entries = pass->authored->entries.data;
    pass->calls += c->result->work.callbacks;
    const size_t count = litryn_content_assembly_event_count(c->assembly);
    for (size_t i = 0; i < count; ++i)
    {
        litryn_assembly_event e;
        litryn_result s = litryn_content_assembly_event(c->assembly, i, &e);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (e.kind != LITRYN_ASSEMBLY_ENTER)
        {
            continue;
        }
        if (!e.authored)
        {
            s = collect_generated(c, &e);
        }
        else if (!e.invocation && !e.collected)
        {
            litryn_authored_node_info info;
            s = litryn_authored_result_node(d->authored, e.node, &info);
            if (s != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                if (s != LITRYN_OK)
                {
                    return s;
                }
                continue;
            }
            litryn_authored_construct_info construct;
            s = litryn_authored_result_construct(d->authored, e.node, &construct);
            if (s != LITRYN_OK)
            {
                return s;
            }
            if (construct.core_form == LITRYN_AUTHORED_CORE_REF ||
                construct.core_form == LITRYN_AUTHORED_CORE_LINK)
            {
                bool present = false;
                litryn_semantic_reference r;
                s = litryn_semantic_read_reference(pass->out, d->source, d->source_id, d->authored,
                                                   e.node, pass->story, &present, &r);
                if (s == LITRYN_OK && present)
                {
                    s = litryn_vector_append(&pass->out->references, &r, 1);
                }
            }
            else if (construct.core_form == LITRYN_AUTHORED_CORE_HEADING ||
                     construct.core_form == LITRYN_AUTHORED_CORE_FIGURE ||
                     construct.core_form == LITRYN_AUTHORED_CORE_TABLE ||
                     construct.core_form == LITRYN_AUTHORED_CORE_CAPTION ||
                     construct.core_form == LITRYN_AUTHORED_CORE_ITEM ||
                     construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
                     construct.core_form == LITRYN_AUTHORED_CORE_EQUATION ||
                     construct.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                const litryn_semantic_entry *entry =
                    litryn_semantic_find_node(pass->authored, e.node);
                if (entry && !pass->seen[(size_t)(entry - entries)])
                {
                    pass->seen[(size_t)(entry - entries)] = true;
                    s = litryn_semantic_index_add(pass->out, entry);
                }
            }
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

/* A node's whole extent. */
static litryn_result whole_of(const litryn_authored_result *authored, litryn_authored_handle node,
                              litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    litryn_result s = litryn_authored_result_node(authored, node, &info);
    *out = (litryn_authored_origin){0};
    for (size_t i = 0; s == LITRYN_OK && i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        s = litryn_authored_result_origin(authored, node, i, &origin);
        if (s == LITRYN_OK && origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
        }
    }
    return s;
}

/* A stated change of items of the story's text (litryn_document_change): the story's
 * realization made by the driver from its last one (litryn_content_realize_driven), when the root
 * child the edits were in holds this story's text. Nothing before realization reads the text of a
 * story whose realization declares its chunks, which ran no call: the statement, the last view and
 * the numbers its chunks read decide alone. */
static litryn_result take_last(coordinator *c, bool *taken)
{
    const litryn_document_request *r = c->request;
    const litryn_document_change *e = &r->change;
    const litryn_authored_result *authored = r->document.authored;
    const litryn_authored_handle text = c->report.identity.story_content;
    litryn_evaluated_snapshot view;
    litryn_result s = litryn_evaluated_get(r->last, &view);
    if (s != LITRYN_OK || !e->splice_count || e->splice_count > LITRYN_CONTENT_SPLICES ||
        e->revision != r->revision || view.identity.revision != e->since ||
        !litryn_authored_handle_is_valid(text))
    {
        return s;
    }
    litryn_authored_handle root;
    litryn_authored_handle declaration;
    litryn_authored_origin outer;
    litryn_authored_origin inner;
    s = litryn_authored_result_root_content(authored, &root);
    if (s == LITRYN_OK &&
        litryn_authored_result_child(authored, root, e->root_child, &declaration) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (s == LITRYN_OK)
    {
        s = whole_of(authored, declaration, &outer);
    }
    if (s == LITRYN_OK)
    {
        s = whole_of(authored, text, &inner);
    }
    if (s != LITRYN_OK || outer.source_entry || inner.source_entry || inner.start < outer.start ||
        inner.start + inner.length > outer.start + outer.length)
    {
        return s;
    }
    litryn_content_realized last;
    s = litryn_evaluated_realized(r->last, &last);
    litryn_content_drive_request q = {
        .last = &last,
        .source = r->document.source,
        .authored = authored,
        .semantics = r->document.semantics ? r->document.semantics
                                           : litryn_publishing_semantics(r->document.publishing),
        .text = text,
        .document = &r->document,
        .baseline = r->baseline,
        .revision = r->revision,
        .identity = r->identity,
        .source_length = r->source_length,
        .calls = r->limits.calls,
        .splices = e->splices,
        .splice_count = e->splice_count,
        .replaced = e->replaced,
        .replaced_count = e->replaced_count,
        .reuse = r->text};
    if (s != LITRYN_OK || !flow_remaining(c, &q.limits))
    {
        return s;
    }
    /* The numbers read again: those that changed since the last view's revision, when the
     * reading of its index is known. */
    litryn_semantic_changes changes;
    s = litryn_semantic_changes_init(&changes, c->allocator);
    if (s == LITRYN_OK && !r->document.semantics && r->document.semantic_reading_length &&
        r->document.semantic_revision == e->since)
    {
        s = litryn_semantic_changes_state(&changes, q.semantics, r->document.semantic_reading,
                                          r->document.semantic_reading_length, e->since);
        q.changes = s == LITRYN_OK && changes.stated ? &changes : NULL;
        q.pages_stated = r->document.pages_stated;
        q.pages_changed = r->document.pages_changed;
        q.pages_changed_count = r->document.pages_changed_count;
    }
    litryn_content_realization *made = NULL;
    s = s == LITRYN_OK ? litryn_content_realize_driven(c->allocator, &q, &c->report.local, &made)
                       : s;
    litryn_semantic_changes_destroy(&changes);
    if (s == LITRYN_OK && made)
    {
        c->result->realized = made;
        c->result->driven = true;
        c->result->driven_from = view.identity;
        c->result->driven_story = view.story_content;
        c->report.realization.outcome = LITRYN_CONTENT_REALIZED;
        *taken = true;
    }
    return s;
}

static litryn_result evaluate(coordinator *c)
{
    const litryn_document_request *r = c->request;
    litryn_result s = litryn_content_context_validate(c->allocator, &r->document, r->baseline,
                                                      r->limits.flow, &c->report.realization);
    if (s != LITRYN_OK)
    {
        return s;
    }
    c->result->work.context = c->report.realization.work;
    if (c->report.realization.outcome != LITRYN_CONTENT_REALIZED)
    {
        /* Located as realization's refusals are: a style's value the text starts from among
         * them. */
        c->report.outcome = LITRYN_DOCUMENT_CONTEXT;
        return misplaced_lua(c);
    }
    s = r->document.publishing
            ? litryn_composition_resolve_publishing(
                  c->allocator, r->document.source, r->document.source_id, r->document.authored,
                  &c->result->work.context.flow, r->document.publishing, r->document.story,
                  &c->report.composition)
            : litryn_composition_resolve(c->allocator, r->document.source, r->document.source_id,
                                         r->document.authored, &c->result->work.context.flow,
                                         &c->report.composition);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (c->report.composition.outcome != LITRYN_DOCUMENT_CONFIG_RESOLVED)
    {
        c->report.outcome = LITRYN_DOCUMENT_COMPOSITION;
        unsigned char explained[256]; /* One sentence of the field's own words. */
        const size_t length =
            litryn_composition_explain(&c->report.composition, explained, sizeof(explained));
        s = said_held(c, explained, length);
        if (s != LITRYN_OK)
        {
            return s;
        }
        const unsigned char *const words = c->report.diagnostic;
        if (litryn_authored_handle_is_valid(c->report.composition.subject) &&
            c->report.composition.origin.length)
        {
            /* An option of the document's style in error, at its value (3035), or written twice
             * along its chain (3300). */
            located(c, c->report.composition.origin,
                    c->report.composition.outcome == LITRYN_DOCUMENT_CONFIG_CONFLICT
                        ? LITRYN_PUBLISHING_HINT_OPTION_TWICE
                        : LITRYN_PUBLISHING_HINT_VALUE_KIND);
            /* Its words are composition's, which name the field and what it takes. */
            c->report.diagnostic = words;
            c->report.runtime.diagnostic_length = length;
        }
        return LITRYN_OK;
    }
    const litryn_composition_placement at = c->report.composition.spec.placement;
    if (r->document.publishing &&
        (at == LITRYN_COMPOSITION_PLACE_OUTSIDE || at == LITRYN_COMPOSITION_PLACE_INSIDE))
    {
        litryn_publishing_view model;
        s = litryn_publishing_get(r->document.publishing, &model);
        if (s != LITRYN_OK)
        {
            return s;
        }
        const litryn_publishing_side side =
            litryn_publishing_alignment_side(&model, r->document.story);
        c->report.composition.spec.left_page = side == LITRYN_PUBLISHING_SIDE_LEFT;
    }
    c->result->composition = c->report.composition.spec;
    s = litryn_composition_amounts_intern(c->allocator, &c->report.composition,
                                          &c->result->work.context.flow, &c->result->protrusion);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (r->last && r->change.stated && r->document.publishing && r->text.locate && !c->pass)
    {
        bool taken = false;
        s = take_last(c, &taken);
        if (s != LITRYN_OK || taken)
        {
            return s;
        }
    }
    litryn_assembly_request ar = {.document = r->document,
                                  .revision = r->revision,
                                  .source_length = r->source_length,
                                  .identity = r->identity,
                                  .calls = r->limits.calls};
    if (!flow_remaining(c, &ar.limits))
    {
        return LITRYN_OK;
    }
    s = litryn_content_assembly_create(c->allocator, &ar, &c->assembly);
    if (s != LITRYN_OK)
    {
        return s;
    }
    s = litryn_content_assembly_report(c->assembly, &c->report.assembly);
    if (s != LITRYN_OK)
    {
        return s;
    }
    c->report.setup = c->report.assembly.setup;
    c->report.identity.setup = c->report.setup;
    c->result->work.assembly = c->report.assembly.work;
    if (c->report.assembly.outcome != LITRYN_ASSEMBLY_READY)
    {
        c->report.outcome = LITRYN_DOCUMENT_ASSEMBLY;
        return misplaced_lua(c);
    }
    litryn_command_manifest_report declared;
    s = litryn_command_manifest_collect(
        c->allocator, r->document.source, r->document.source_id, r->document.authored,
        (litryn_command_manifest_limits){.commands = r->registrations, .schema = r->registry},
        &declared);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (declared.outcome != LITRYN_COMMAND_MANIFEST_VALID)
    {
        manifest_refusal(c, declared.outcome, declared.origin);
        return LITRYN_OK;
    }
    c->declared = declared.result;
    /* Helpers are optional: a document whose commands need none has no root \\lua, and one
     * whose commands are all value: functions runs no Lua at all. */
    if (!r->untrusted && (litryn_authored_handle_is_valid(c->report.setup) ||
                          litryn_command_manifest_has_lua(declared.result)))
    {
        s = prepare(c, &c->result->prepared);
    }
    if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        return s;
    }
    for (;;)
    {
        s = litryn_content_assembly_next(c->assembly, &c->report.assembly);
        if (s != LITRYN_OK)
        {
            return s;
        }
        c->result->work.assembly = c->report.assembly.work;
        if (c->report.assembly.outcome == LITRYN_ASSEMBLY_COMPLETE)
        {
            break;
        }
        if (c->report.assembly.outcome != LITRYN_ASSEMBLY_NEEDS_CALL)
        {
            c->report.outcome = LITRYN_DOCUMENT_ASSEMBLY;
            return misplaced_lua(c);
        }
        c->report.invocation = c->report.assembly.subject;
        c->report.call = c->report.assembly.call;
        litryn_authored_node_info subject;
        s = litryn_authored_result_node(r->document.authored, c->report.invocation, &subject);
        const bool problem = s == LITRYN_OK && litryn_content_assembly_problem(
                                                   &r->document, c->report.invocation, subject);
        if (problem)
        {
            s = problem_stand_in(c);
        }
        if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
        {
            return s;
        }
        if (problem)
        {
            continue;
        }
        bool known = false;
        bool value = false;
        litryn_command_returns returns = LITRYN_COMMAND_RETURNS_INLINE;
        litryn_command_takes takes = LITRYN_COMMAND_TAKES_NONE;
        s = route_call(c, &known, &value, &returns, &takes);
        if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
        {
            return s;
        }
        if (value)
        {
            /* A result of another kind than its place: refused natively, before any Lua. */
            static const char message[] =
                "This is a value: command; it stands in an option value, as in width: \\name(2)";
            c->report.outcome = LITRYN_DOCUMENT_CALL;
            said(c, message);
            return LITRYN_OK;
        }
        if (!known)
        {
            /* A call to no command stands as its bytes in a problem mark. */
            s = problem_stand_in(c);
            if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
            {
                return s;
            }
            continue;
        }
        c->returns = returns;
        if (returns == LITRYN_COMMAND_RETURNS_VALUE || returns == LITRYN_COMMAND_RETURNS_VISUAL)
        {
            /* Its kind decides where it stands, before any Lua (LANGUAGE §9): a value in an
             * option value; a visual among visuals or in text, where the publication graph draws
             * it, so a call met here is one no graph drew (content evaluated without one). */
            static const char value_message[] =
                "This command returns a value: it stands in an option value, as in width: "
                "\\name(2)";
            static const char visual_message[] =
                "This command returns a visual: it is drawn by the publication, in a page, group "
                "or artwork, in text or as a figure's picture";
            const char *message =
                returns == LITRYN_COMMAND_RETURNS_VALUE ? value_message : visual_message;
            c->report.outcome = LITRYN_DOCUMENT_CALL;
            said(c, message);
            return LITRYN_OK;
        }
        if (returns == LITRYN_COMMAND_RETURNS_BLOCKS)
        {
            /* Its kind decides where it stands, before any Lua: on its own lines. */
            bool alone = false;
            s = stands_alone(c, &alone);
            if (s != LITRYN_OK)
            {
                return s;
            }
            if (!alone)
            {
                static const char message[] =
                    "This command returns blocks: it stands on its own lines, not inside a "
                    "paragraph";
                c->report.outcome = LITRYN_DOCUMENT_CALL;
                said(c, message);
                return LITRYN_OK;
            }
        }
        if (takes == LITRYN_COMMAND_TAKES_INLINE)
        {
            bool one = true;
            s = inline_body(c, &one);
            if (s != LITRYN_OK)
            {
                return s;
            }
            if (!one)
            {
                static const char message[] =
                    "This command takes inline text: its body is one paragraph, with no blank "
                    "line";
                c->report.outcome = LITRYN_DOCUMENT_CALL;
                said(c, message);
                return LITRYN_OK;
            }
        }
        s = r->untrusted ? stand_in(c) : evaluate_call(c);
        if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
        {
            return s;
        }
    }
    if (c->pass)
    {
        return collect_story(c);
    }
    litryn_content_realize_request rr = {.assembly = c->assembly,
                                         .identity = r->identity,
                                         .baseline = r->baseline,
                                         .document = &r->document,
                                         .text = r->text};
    /* Chunks may be held past this document (a view, the story store): never its counting
     * allocator, but its caller's, which outlives it, unless the request names one. */
    if (!litryn_allocator_is_valid(rr.text.chunks))
    {
        rr.text.chunks = c->result->allocator;
    }
    if (!flow_remaining(c, &rr.limits))
    {
        return LITRYN_OK;
    }
    s = litryn_content_realize(c->allocator, &rr, &c->report.realization);
    if (s != LITRYN_OK)
    {
        return s;
    }
    c->result->work.realization = c->report.realization.work;
    c->result->realized = c->report.realization.result;
    c->report.realization.result = NULL;
    if (c->report.realization.outcome != LITRYN_CONTENT_REALIZED)
    {
        c->report.outcome = LITRYN_DOCUMENT_REALIZATION;
        return misplaced_lua(c);
    }
    return LITRYN_OK;
}

static void copy_failure_route(coordinator *c)
{
    if (c->assembly == NULL || c->report.outcome == LITRYN_DOCUMENT_EVALUATED)
    {
        return;
    }
    size_t call = c->report.call;
    if (c->report.outcome == LITRYN_DOCUMENT_ASSEMBLY)
    {
        call = c->report.assembly.call;
    }
    else if (c->report.outcome == LITRYN_DOCUMENT_REALIZATION)
    {
        if (!c->report.realization.has_occurrence)
        {
            return;
        }
        call = c->report.realization.subject.call;
    }
    while (call != SIZE_MAX && c->report.route_count < 32)
    {
        litryn_assembly_call entry;
        if (litryn_content_assembly_call(c->assembly, call, &entry) != LITRYN_OK)
        {
            break;
        }
        c->report.route[c->report.route_count++] =
            (litryn_document_call_route){.call = call,
                                         .parent_call = entry.parent_call,
                                         .invocation = entry.invocation,
                                         .whole = entry.whole};
        call = entry.parent_call;
    }
    c->report.route_truncated = c->report.route_count == 32 && call != SIZE_MAX;
}

static litryn_result run(litryn_allocator allocator, const litryn_document_request *r,
                         semantic_pass *pass, litryn_document_report *out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL ||
        r->document.source == NULL || r->document.authored == NULL || r->limits.calls == 0 ||
        r->limits.storage_bytes == 0 || r->limits.payload_bytes == 0 ||
        r->limits.instructions == 0 || r->limits.native_operations == 0 ||
        r->limits.table_entries == 0 || r->limits.registry_visits == 0 ||
        r->limits.registry_bytes == 0 || r->limits.binding_visits == 0 ||
        r->limits.binding_bytes == 0 || r->limits.graph_nodes == 0 || r->limits.graph_edges == 0 ||
        r->limits.graph_bytes == 0 || r->limits.flow.visits == 0 ||
        r->limits.flow.inspected_bytes == 0 || r->limits.flow.records == 0 ||
        r->limits.flow.persistent_empty == 0 || r->limits.flow.logical_bytes == 0 ||
        r->limits.flow.depth == 0 || r->limits.flow.storage_bytes == 0 ||
        !litryn_luajit_limits_valid(r->operation) || r->registrations == 0 ||
        r->registrations > INT_MAX - 1 || r->binding.fields == 0 || r->binding.bytes == 0 ||
        r->binding.visits == 0 || r->binding.depth == 0 || r->binding.storage_bytes == 0 ||
        r->registry.fields == 0 || r->registry.bytes == 0 || r->registry.visits == 0 ||
        r->registry.depth == 0 || r->registry.storage_bytes == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->revision != litryn_source_revision(r->document.source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (r->source_length != litryn_source_length(r->document.source))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_u32 page_number = 0;
    const char *page_label = ""; /* The graph's, which outlives this evaluation. */
    litryn_document_report initial = {.setup = litryn_authored_handle_null(),
                                      .invocation = litryn_authored_handle_null(),
                                      .identity = {.evaluation = r->identity,
                                                   .revision = r->revision,
                                                   .source_id = r->document.source_id,
                                                   .source_length = r->source_length,
                                                   .setup = litryn_authored_handle_null(),
                                                   .story_content = litryn_authored_handle_null()},
                                      .call = SIZE_MAX};
    const char *story_id = ""; /* The graph's, held again in the result's names. */
    if (r->document.publishing)
    {
        litryn_authored_handle body;
        litryn_result association = litryn_publishing_bind(
            r->document.publishing, r->document.source, r->document.source_id, r->document.authored,
            r->document.story, &body);
        if (association != LITRYN_OK)
        {
            return association;
        }
        litryn_publishing_view publishing;
        association = litryn_publishing_get(r->document.publishing, &publishing);
        if (association != LITRYN_OK)
        {
            return association;
        }
        const size_t instance = publishing.stories[r->document.story].instance;
        if (instance)
        {
            const size_t page = publishing.instances[instance - 1].page;
            page_number = (litryn_u32)(page + 1);
            if (page < publishing.page_count)
            {
                page_label = publishing.pages[page].label;
            }
        }
        initial.identity.story_source = r->document.source;
        initial.identity.story_authored = r->document.authored;
        initial.identity.story_content = body;
        story_id = publishing.stories[r->document.story].id;
    }
    if (r->limits.storage_bytes < sizeof(litryn_document_result))
    {
        initial.outcome = LITRYN_DOCUMENT_LIMIT;
        initial.limit = LITRYN_DOCUMENT_LIMIT_STORAGE;
        *out = initial;
        return LITRYN_OK;
    }
    litryn_document_result *result = NULL;
    litryn_result s = litryn_allocate(allocator, sizeof(*result), _Alignof(litryn_document_result),
                                      (void **)&result);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *result = (litryn_document_result){
        .allocator = allocator,
        .capacity = r->limits.storage_bytes,
        .work = {.allocations = 1, .live_bytes = sizeof(*result), .peak_bytes = sizeof(*result)}};
    result->page_number = page_number;
    result->page_label = "";
    coordinator c = {.request = r,
                     .result = result,
                     .report = initial,
                     .pass = pass,
                     .allocator = {.user = result, .allocate = allocate, .deallocate = release}};
    /* Its diagnostic is the caller's, past the result's life. */
    litryn_held_text_init(&c.report.text, allocator);
    if (r->document.publishing)
    {
        /* A call's arguments sit in the document, a library's command's too. */
        c.names = litryn_publishing_names_init(&c.scope, r->document.publishing, r->document.source,
                                               r->document.source_id, r->document.authored);
        c.values = (litryn_command_values){.user = &c, .read = read_argument};
    }
    s = litryn_vector_init(&result->calls, c.allocator, sizeof(litryn_luajit_result *),
                           _Alignof(litryn_luajit_result *));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&result->stand_ins, c.allocator, sizeof(litryn_content_value *),
                               _Alignof(litryn_content_value *));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&result->unknown, c.allocator, sizeof(litryn_semantic_issue),
                               _Alignof(litryn_semantic_issue));
        litryn_held_text_init(&result->names, c.allocator);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_held_text_copy(&result->names, story_id, &c.report.identity.story_id);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_held_text_copy(&result->names, page_label, &result->page_label);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&result->answers, c.allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_protrusion_tables_init(&result->protrusion, c.allocator);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c.bindings, c.allocator, sizeof(litryn_content_binding),
                               _Alignof(litryn_content_binding));
    }
    if (s == LITRYN_OK)
    {
        s = evaluate(&c);
    }
    copy_failure_route(&c);
    litryn_content_assembly_destroy(c.assembly);
    litryn_command_manifest_destroy(c.declared);
    litryn_vector_destroy(&c.bindings);
    if (result->limited && !result->failed)
    {
        (void)limit(&c, LITRYN_DOCUMENT_LIMIT_STORAGE);
        s = LITRYN_OK;
    }
    else if (s == LITRYN_ERROR_LIMIT)
    {
        (void)limit(&c, LITRYN_DOCUMENT_LIMIT_FLOW);
        s = LITRYN_OK;
    }
    c.report.work = result->work;
    if (s != LITRYN_OK || c.report.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        litryn_document_destroy(result);
        if (s == LITRYN_OK)
        {
            c.report.work.live_bytes = 0;
            *out = c.report;
        }
        else
        {
            litryn_document_report_release(&c.report);
        }
        return s;
    }
    if (pass)
    {
        litryn_document_destroy(result);
        c.report.work.live_bytes = 0;
        *out = c.report;
        return LITRYN_OK;
    }
    c.report.result = result;
    result->source_identity = r->document.source;
    result->identity = c.report.identity;
    result->identity.setup = c.report.setup;
    *out = c.report;
    return LITRYN_OK;
}

/* The call in text holding a refusal's option or value, which stands in for it, or null. */
static litryn_result refused_call(const litryn_document_request *r,
                                  const litryn_document_report *report, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    if (report->outcome != LITRYN_DOCUMENT_REALIZATION || !report->has_origin ||
        report->origin.source_entry)
    {
        return LITRYN_OK;
    }
    const litryn_problem_class kind =
        litryn_problem_class_of(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)report->hint);
    if (report->hint == LITRYN_PUBLISHING_HINT_NONE ||
        (kind != LITRYN_PROBLEM_CLASS_OPTION && kind != LITRYN_PROBLEM_CLASS_TEXT &&
         kind != LITRYN_PROBLEM_CLASS_OBJECT && kind != LITRYN_PROBLEM_CLASS_FILE))
    {
        return LITRYN_OK;
    }
    return litryn_publishing_call_in_text(r->document.authored, report->origin, out);
}

/* The bytes `call` was written as. */
static litryn_result call_whole(const litryn_authored_result *authored, litryn_authored_handle call,
                                litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    litryn_result s = litryn_authored_result_node(authored, call, &n);
    for (size_t i = 0; s == LITRYN_OK && i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        s = litryn_authored_result_origin(authored, call, i, &o);
        if (s == LITRYN_OK && o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = o;
            break;
        }
    }
    return s;
}

/* Whether `at` lies within the bytes `call` was written as. */
static litryn_result within(const litryn_authored_result *authored, litryn_authored_handle call,
                            litryn_authored_origin at, bool *out)
{
    *out = false;
    litryn_authored_node_info n;
    litryn_result s = litryn_authored_result_node(authored, call, &n);
    for (size_t i = 0; s == LITRYN_OK && i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        s = litryn_authored_result_origin(authored, call, i, &o);
        if (s == LITRYN_OK && o.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = !at.source_entry && at.start >= o.start &&
                   at.start + at.length <= o.start + o.length;
            break;
        }
    }
    return s;
}

/* Whether evaluation refused at what it reads of the text or its styles, which may stand in. */
static bool standable(const litryn_document_report *report)
{
    return report->outcome == LITRYN_DOCUMENT_REALIZATION ||
           report->outcome == LITRYN_DOCUMENT_CONTEXT ||
           report->outcome == LITRYN_DOCUMENT_COMPOSITION;
}

/* The option of a declaration (a style's, the document's) holding a refusal's value or option in
 * error, which is left out (LANGUAGE "Problems and their stand-ins"), or null: one in text stands
 * in with its call. */
static litryn_result refused_option(const litryn_document_request *r,
                                    const litryn_document_report *report,
                                    litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    /* Bytes no UTF-8 holds in a value are that value's error: its option is left out. */
    if (!standable(report) || !report->has_origin || report->origin.source_entry ||
        !r->document.publishing || report->hint == LITRYN_PUBLISHING_HINT_NONE ||
        (litryn_problem_class_of(LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)report->hint) !=
             LITRYN_PROBLEM_CLASS_OPTION &&
         report->hint != LITRYN_PUBLISHING_HINT_MALFORMED_TEXT))
    {
        return LITRYN_OK;
    }
    return litryn_publishing_option_at(r->document.authored, report->origin, out);
}

/* A refusal at an option or value of a call in text is that call's problem: the call stands in as
 * its bytes, and the text is evaluated again (LANGUAGE "Problems and their stand-ins": an option
 * or value in error there marks the whole call). A call whose bytes cannot stand where it is
 * written (a figure's picture) widens to the call in text holding it (the figure). One at an
 * option of a declaration the text reads (a style's value, through `text-style:`, `base:` or the
 * document's style) leaves that option out, and the text is evaluated again with the graph read
 * so. Each round stands one more call or option in, so the rounds end; a refusal nothing in text
 * or in a declaration holds refuses as before, and so does one nothing can stand in for: the
 * first refusal is reported. */
litryn_result litryn_document_evaluate(litryn_allocator allocator, const litryn_document_request *r,
                                       litryn_document_report *out)
{
    litryn_result s = run(allocator, r, NULL, out);
    if (s != LITRYN_OK || !r || !standable(out))
    {
        return s;
    }
    litryn_document_request request = *r;
    const size_t count = litryn_authored_result_node_count(r->document.authored);
    unsigned char *standing = NULL;
    litryn_vector found = {0}, options = {0};
    litryn_publishing *reading = NULL; /* The graph read without `options`. */
    s = litryn_vector_init(&found, allocator, sizeof(litryn_semantic_issue),
                           _Alignof(litryn_semantic_issue));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&options, allocator, sizeof(litryn_authored_handle),
                               _Alignof(litryn_authored_handle));
    }
    while (s == LITRYN_OK && standable(out))
    {
        litryn_authored_handle option;
        s = refused_option(r, out, &option);
        if (s == LITRYN_OK && litryn_authored_handle_is_valid(option))
        {
            const litryn_authored_handle *left = options.data;
            bool again = false;
            for (size_t i = 0; i < options.length; ++i)
            {
                again |= left[i].index == option.index;
            }
            if (again)
            {
                break; /* Left out already: it refuses. */
            }
            const litryn_semantic_issue issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                                 .origin = out->origin,
                                                 .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                         (unsigned)out->hint};
            s = litryn_vector_append(&options, &option, 1);
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&found, &issue, 1);
            }
            litryn_publishing *next = NULL;
            if (s == LITRYN_OK)
            {
                s = litryn_publishing_leaving_out(allocator, r->document.publishing, options.data,
                                                  options.length, &next);
            }
            if (s != LITRYN_OK)
            {
                break;
            }
            litryn_publishing_destroy(reading);
            reading = next;
            request.document.publishing = reading;
            /* The refusal before this round gives back its text: this round's replaces it. */
            litryn_document_report_release(out);
            *out = (litryn_document_report){0};
            s = run(allocator, &request, NULL, out);
            continue;
        }
        if (s != LITRYN_OK || out->outcome != LITRYN_DOCUMENT_REALIZATION)
        {
            break;
        }
        /* An object at a column's edge where none stands (3305, 3419) stands at its anchor line,
         * named by its `anchor` value; any other refusal's call stands as its bytes. */
        litryn_authored_handle call = out->realization.authored_subject;
        unsigned char kind = LITRYN_CONTENT_STAND_IN_EDGE;
        if ((out->hint != LITRYN_PUBLISHING_HINT_ANCHOR_SITE &&
             out->hint != LITRYN_PUBLISHING_HINT_ANCHOR_CELL) ||
            !out->has_origin || !litryn_authored_handle_is_valid(call))
        {
            kind = LITRYN_CONTENT_STAND_IN_CALL;
            s = refused_call(r, out, &call);
        }
        if (s != LITRYN_OK || !litryn_authored_handle_is_valid(call) || call.index >= count ||
            (standing && (standing[call.index] & kind)))
        {
            break;
        }
        if (!standing)
        {
            s = litryn_allocate(allocator, count, 1, (void **)&standing);
            if (s != LITRYN_OK)
            {
                break;
            }
            memset(standing, 0, count);
        }
        standing[call.index] |= kind;
        /* A list nested too deep is the limit's problem (2002), standing as its bytes. */
        const bool deep = out->realization.typography_outcome == LITRYN_TYPOGRAPHY_LIST_DEPTH;
        const litryn_semantic_issue issue = {
            .kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
            .origin = out->origin,
            .code = deep ? litryn_semantic_issue_code(
                               &(litryn_semantic_issue){.kind = LITRYN_SEMANTIC_LIST_DEPTH})
                         : LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)out->hint};
        /* A problem the graph left out what the call holds for is the graph's, which lists it
         * where it stands (a file where it is named). */
        litryn_authored_origin whole = {0};
        s = call_whole(r->document.authored, call, &whole);
        if (s == LITRYN_OK && left_out_within(r->document.publishing, whole) != out->hint)
        {
            s = litryn_vector_append(&found, &issue, 1);
        }
        request.document.stand_in = standing;
        request.document.stand_in_count = count;
        if (s != LITRYN_OK)
        {
            break;
        }
        /* The refusal before this round, kept with its text until this round's is known. */
        litryn_document_report before = *out;
        *out = (litryn_document_report){0};
        s = run(allocator, &request, NULL, out);
        bool again = false;
        if (s == LITRYN_OK && out->outcome != LITRYN_DOCUMENT_EVALUATED && out->has_origin)
        {
            s = within(r->document.authored, call, out->origin, &again);
        }
        /* Its bytes cannot stand there: the call in text holding it stands in instead, for the
         * same problem, until one can or none holds it. */
        while (s == LITRYN_OK && again)
        {
            litryn_authored_handle around;
            s = litryn_publishing_call_around(r->document.authored, call, &around);
            if (s != LITRYN_OK || !litryn_authored_handle_is_valid(around) ||
                around.index >= count || (standing[around.index] & LITRYN_CONTENT_STAND_IN_CALL))
            {
                litryn_document_report_release(out);
                *out = before;
                before = (litryn_document_report){0};
                break;
            }
            standing[around.index] |= LITRYN_CONTENT_STAND_IN_CALL;
            call = around;
            litryn_document_report_release(out);
            *out = (litryn_document_report){0};
            s = run(allocator, &request, NULL, out);
            again = false;
            if (s == LITRYN_OK && out->outcome != LITRYN_DOCUMENT_EVALUATED && out->has_origin)
            {
                s = within(r->document.authored, call, out->origin, &again);
            }
        }
        litryn_document_report_release(&before);
        if (again)
        {
            break;
        }
    }
    if (s == LITRYN_OK && out->result && found.length)
    {
        /* Listed with the calls to no command it stood in among. */
        out->result->left_out = options.length;
        s = litryn_vector_append(&out->result->unknown, found.data, found.length);
        if (s != LITRYN_OK)
        {
            litryn_document_destroy(out->result);
            out->result = NULL;
        }
    }
    litryn_publishing_destroy(reading);
    litryn_vector_destroy(&options);
    litryn_vector_destroy(&found);
    if (standing)
    {
        litryn_deallocate(allocator, standing, count, 1);
    }
    return s;
}

struct litryn_document_semantics
{
    litryn_allocator allocator;
    size_t references, calls;
    litryn_semantic_index index;
    /* What Lua in text made: records, their spellings' bytes, and the pictures read from them. */
    litryn_vector pictures, spelled, views;
    litryn_publishing_pictures drawn;
};

static int picture_order(const void *a, const void *b)
{
    const litryn_publishing_picture *x = a, *y = b;
    const size_t shorter = x->length < y->length ? x->length : y->length;
    const int bytes = shorter ? memcmp(x->spelling, y->spelling, shorter) : 0;
    return bytes ? bytes : (x->length > y->length) - (x->length < y->length);
}

static bool origin_before(litryn_authored_origin a, litryn_authored_origin b)
{
    return a.source_entry != b.source_entry ? a.source_entry < b.source_entry : a.start < b.start;
}

/* The pictures by spelling, each once: at its earliest call, in text when any call set it there,
 * so the set and its order are the same however the stories came to it. */
static litryn_result pictures_finish(litryn_document_semantics *h)
{
    const picture_record *records = h->pictures.data;
    const unsigned char *bytes = h->spelled.data;
    const size_t count = h->pictures.length;
    const litryn_result reserved = litryn_vector_reserve(&h->views, count);
    if (reserved != LITRYN_OK)
    {
        return reserved;
    }
    litryn_publishing_picture *items = h->views.data;
    for (size_t i = 0; i < count; ++i)
    {
        items[i] = (litryn_publishing_picture){.spelling = bytes + records[i].offset,
                                               .length = records[i].length,
                                               .call = records[i].call,
                                               .in_text = records[i].in_text};
    }
    if (count > 1)
    {
        qsort(items, count, sizeof(*items), picture_order);
    }
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (kept && !picture_order(&items[kept - 1], &items[i]))
        {
            litryn_publishing_picture *p = &items[kept - 1];
            p->in_text = p->in_text || items[i].in_text;
            p->call = origin_before(items[i].call, p->call) ? items[i].call : p->call;
            continue;
        }
        items[kept++] = items[i];
    }
    h->views.length = kept;
    h->drawn = (litryn_publishing_pictures){.items = items, .count = kept};
    return LITRYN_OK;
}

/* Each story's work comes out of the allowance the next one sees. */
static bool debit_semantics(litryn_document_limits *l, const litryn_document_work *w, size_t calls)
{
#define SPEND(limit, used) \
    do \
    { \
        if ((used) >= (limit)) \
            return false; \
        (limit) -= (used); \
    } while (0)
    SPEND(l->calls, calls);
    SPEND(l->payload_bytes, w->payload_bytes);
    SPEND(l->table_entries, w->table_entries);
    SPEND(l->instructions, w->instructions);
    SPEND(l->native_operations, w->native_operations);
    SPEND(l->registry_visits, w->registry_visits);
    SPEND(l->registry_bytes, w->registry_bytes);
    SPEND(l->binding_visits, w->binding_visits);
    SPEND(l->binding_bytes, w->binding_bytes);
    SPEND(l->graph_nodes, w->graph_nodes);
    SPEND(l->graph_edges, w->graph_edges);
    SPEND(l->graph_bytes, w->graph_bytes);
#undef SPEND
    return true;
}

litryn_result litryn_document_semantics_collect(litryn_allocator allocator,
                                                const litryn_document_request *r,
                                                litryn_document_semantics **out)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out || !r->document.publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    const litryn_semantic_index *authored = litryn_publishing_semantics(r->document.publishing);
    if (!authored->calls)
    {
        return LITRYN_OK;
    }
    litryn_document_semantics *held = NULL;
    litryn_result s = litryn_allocate(allocator, sizeof(*held), _Alignof(litryn_document_semantics),
                                      (void **)&held);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *held = (litryn_document_semantics){.allocator = allocator, .references = 1};
    s = litryn_semantic_index_init(&held->index, allocator);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&held->pictures, allocator, sizeof(picture_record),
                               _Alignof(picture_record));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&held->spelled, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&held->views, allocator, sizeof(litryn_publishing_picture),
                               _Alignof(litryn_publishing_picture));
    }
    /* The same styles number what calls generate: their ids, kinds and formats held again in
     * this index, which outlives the graph's. */
    const litryn_semantic_style *styles = authored->styles.data;
    for (size_t i = 0; s == LITRYN_OK && i < authored->styles.length; ++i)
    {
        litryn_semantic_style copied = styles[i];
        s = litryn_held_text_copy(&held->index.text, copied.id, &copied.id);
        s = s == LITRYN_OK ? litryn_held_text_copy(&held->index.text, copied.kind, &copied.kind)
                           : s;
        s = s == LITRYN_OK
                ? litryn_semantic_index_hold(&held->index, copied.numbering.format,
                                             copied.numbering.length, &copied.numbering.format)
                : s;
        s = s == LITRYN_OK ? litryn_vector_append(&held->index.styles, &copied, 1) : s;
    }
    bool *seen = NULL;
    const size_t seen_bytes = authored->entries.length ? authored->entries.length : 1;
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(allocator, seen_bytes, _Alignof(bool), (void **)&seen);
    }
    bool complete = s == LITRYN_OK;
    if (s == LITRYN_OK)
    {
        memset(seen, 0, seen_bytes);
    }
    litryn_document_request request = *r;
    request.document.semantics = NULL;
    semantic_pass pass = {.out = &held->index,
                          .authored = authored,
                          .seen = seen,
                          .pictures = &held->pictures,
                          .spelled = &held->spelled};
    const litryn_semantic_story *stories = authored->stories.data;
    const litryn_semantic_entry *entries = authored->entries.data;
    const litryn_semantic_reference *references = authored->references.data;
    size_t entry = 0;
    size_t reference = 0;
    for (size_t i = 0; s == LITRYN_OK && complete && i < authored->stories.length; ++i)
    {
        const size_t story = stories[i].story;
        if (stories[i].calls)
        {
            /* The source-derived index lists this story's stretch; evaluation replaces it. */
            while (entry < authored->entries.length && entries[entry].story == story)
            {
                ++entry;
            }
            while (reference < authored->references.length && references[reference].story == story)
            {
                ++reference;
            }
            request.document.story = story;
            pass.story = story;
            pass.reading = stories[i].reading;
            pass.non_printing = stories[i].non_printing;
            litryn_document_report report = {0};
            const size_t before = pass.calls;
            s = run(allocator, &request, &pass, &report);
            complete = s == LITRYN_OK && report.outcome == LITRYN_DOCUMENT_EVALUATED &&
                       debit_semantics(&request.limits, &report.work, pass.calls - before);
            litryn_document_report_release(&report);
            continue;
        }
        for (; s == LITRYN_OK && entry < authored->entries.length && entries[entry].story == story;
             ++entry)
        {
            s = litryn_semantic_index_add(&held->index, &entries[entry]);
        }
        for (; s == LITRYN_OK && reference < authored->references.length &&
               references[reference].story == story;
             ++reference)
        {
            /* Its target's id held again in this index, which outlives the graph's. */
            litryn_semantic_reference copied = references[reference];
            s = litryn_semantic_index_hold(&held->index, copied.label,
                                           copied.label ? strlen(copied.label) : 0, &copied.label);
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&held->index.references, &copied, 1);
            }
        }
    }
    litryn_deallocate(allocator, seen, seen_bytes, _Alignof(bool));
    /* A list too deep in the source stays a located issue; a generated one refused above. */
    const litryn_semantic_issue *issues = authored->issues.data;
    for (size_t i = 0; s == LITRYN_OK && complete && i < authored->issues.length; ++i)
    {
        if (issues[i].kind == LITRYN_SEMANTIC_LIST_DEPTH)
        {
            litryn_semantic_issue copied = issues[i];
            s = litryn_semantic_index_hold(&held->index, copied.label,
                                           copied.label ? strlen(copied.label) : 0, &copied.label);
            if (s == LITRYN_OK)
            {
                s = litryn_vector_append(&held->index.issues, &copied, 1);
            }
        }
    }
    if (s == LITRYN_OK && complete)
    {
        s = litryn_semantic_index_finish(
            &held->index, false,
            (litryn_semantic_elements){litryn_publishing_element_declared, r->document.publishing});
    }
    if (s == LITRYN_OK && complete)
    {
        s = pictures_finish(held);
    }
    if (s != LITRYN_OK || !complete)
    {
        litryn_document_semantics_release(held);
        return s == LITRYN_ERROR_LIMIT ? LITRYN_OK : s;
    }
    held->calls = pass.calls;
    *out = held;
    return LITRYN_OK;
}

const litryn_semantic_index *litryn_document_semantics_index(const litryn_document_semantics *h)
{
    return h ? &h->index : NULL;
}

size_t litryn_document_semantics_calls(const litryn_document_semantics *h)
{
    return h ? h->calls : 0;
}

const litryn_publishing_pictures *
litryn_document_semantics_pictures(const litryn_document_semantics *h)
{
    return h && h->drawn.count ? &h->drawn : NULL;
}

litryn_document_semantics *litryn_document_semantics_retain(litryn_document_semantics *h)
{
    if (h)
    {
        ++h->references;
    }
    return h;
}

void litryn_document_semantics_release(litryn_document_semantics *h)
{
    if (h && !--h->references)
    {
        const litryn_allocator allocator = h->allocator;
        litryn_semantic_index_destroy(&h->index);
        litryn_vector_destroy(&h->pictures);
        litryn_vector_destroy(&h->spelled);
        litryn_vector_destroy(&h->views);
        litryn_deallocate(allocator, h, sizeof(*h), _Alignof(litryn_document_semantics));
    }
}

void litryn_document_destroy(litryn_document_result *r)
{
    if (r == NULL)
    {
        return;
    }
    litryn_content_realization_destroy(r->realized);
    for (size_t i = 0; i < r->calls.length; ++i)
    {
        litryn_luajit_destroy(((litryn_luajit_result **)r->calls.data)[i]);
    }
    litryn_vector_destroy(&r->calls);
    for (size_t i = 0; i < r->stand_ins.length; ++i)
    {
        litryn_content_destroy(((litryn_content_value **)r->stand_ins.data)[i]);
    }
    litryn_vector_destroy(&r->stand_ins);
    litryn_vector_destroy(&r->unknown);
    litryn_held_text_destroy(&r->names);
    litryn_vector_destroy(&r->answers);
    litryn_protrusion_tables_destroy(&r->protrusion);
    litryn_luajit_destroy(r->prepared);
    for (size_t i = 0; i < r->library_prepared_count; ++i)
    {
        litryn_luajit_destroy(r->library_prepared[i]);
    }
    if (r->library_prepared)
    {
        litryn_deallocate(r->allocator, r->library_prepared,
                          r->library_prepared_count * sizeof(*r->library_prepared),
                          _Alignof(litryn_luajit_result *));
    }
    litryn_deallocate(r->allocator, r, sizeof(*r), _Alignof(litryn_document_result));
}

const litryn_content_realization *litryn_document_realization(const litryn_document_result *r)
{
    return r == NULL ? NULL : r->realized;
}

bool litryn_document_driven(const litryn_document_result *r)
{
    return r && r->driven;
}

bool litryn_document_driven_from(const litryn_document_result *r, const litryn_evaluated_view *view)
{
    litryn_evaluated_snapshot v;
    if (!r || !r->driven || !view || litryn_evaluated_get(view, &v) != LITRYN_OK)
    {
        return false;
    }
    const litryn_evaluated_identity *a = &r->driven_from;
    return v.identity.publication == a->publication && v.identity.evaluation == a->evaluation &&
           v.identity.revision == a->revision && v.identity.source_id.value == a->source_id.value &&
           v.identity.source_length == a->source_length &&
           litryn_authored_handle_equal(v.story_content, r->driven_story);
}

litryn_result litryn_document_get_identity(const litryn_document_result *r,
                                           litryn_document_identity *out)
{
    if (r == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->identity;
    return LITRYN_OK;
}

litryn_result litryn_document_validate_live_source(const litryn_document_result *r,
                                                   const litryn_source *source)
{
    if (!r || !source || r->source_identity != source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != r->identity.revision ||
        litryn_source_length(source) != r->identity.source_length)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return LITRYN_OK;
}

size_t litryn_document_stand_in_count(const litryn_document_result *r)
{
    return r ? r->stand_ins.length : 0;
}

size_t litryn_document_problem_count(const litryn_document_result *r)
{
    return r ? r->problems : 0;
}

size_t litryn_document_left_out(const litryn_document_result *r)
{
    return r ? r->left_out : 0;
}

size_t litryn_document_unknown_count(const litryn_document_result *r)
{
    return r ? r->unknown.length : 0;
}

const litryn_semantic_issue *litryn_document_unknown(const litryn_document_result *r, size_t i)
{
    return r && i < r->unknown.length ? &((const litryn_semantic_issue *)r->unknown.data)[i] : NULL;
}

const litryn_content_value *litryn_document_stand_in(const litryn_document_result *r, size_t index)
{
    return r && index < r->stand_ins.length
               ? ((litryn_content_value *const *)r->stand_ins.data)[index]
               : NULL;
}

size_t litryn_document_answer_count(const litryn_document_result *r)
{
    return r == NULL ? 0 : r->answers.length;
}

bool litryn_document_answered_by_stand_in(const litryn_document_result *r, size_t index)
{
    return r && index < r->answers.length &&
           ((const unsigned char *)r->answers.data)[index] != ANSWER_RAN;
}

bool litryn_document_answered_by_problem(const litryn_document_result *r, size_t index)
{
    return r && index < r->answers.length &&
           ((const unsigned char *)r->answers.data)[index] == ANSWER_PROBLEM;
}

size_t litryn_document_call_count(const litryn_document_result *r)
{
    return r == NULL ? 0 : r->calls.length;
}

litryn_result litryn_document_call(const litryn_document_result *r, size_t index,
                                   litryn_luajit_view *out)
{
    if (r == NULL || index >= r->calls.length || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_luajit_get(((litryn_luajit_result **)r->calls.data)[index], out);
}

const litryn_protrusion_tables *litryn_document_protrusion_tables(const litryn_document_result *r)
{
    return r ? &r->protrusion : NULL;
}

litryn_result litryn_document_composition(const litryn_document_result *r,
                                          litryn_composition_spec *out)
{
    if (!r || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = r->composition;
    return LITRYN_OK;
}
