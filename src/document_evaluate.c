#include "document_evaluate.h"
#include "library.h"
#include "litryn/vector.h"
#include <limits.h>
#include <stdint.h>
#include <string.h>

struct litryn_document_result
{
    litryn_allocator allocator;
    litryn_document_work work;
    litryn_document_identity identity;
    litryn_composition_spec composition;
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
    char page_label[64];
    litryn_vector calls;
    litryn_vector stand_ins; /* Untrusted: each call's needs-trust Content, owned here. */
    litryn_content_realization *realized;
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
} semantic_pass;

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
            target.library_values[0].first = values.value_count ? values.values[0].id : NULL;
            target.library_values[0].stride = sizeof(*values.values);
            target.library_values[0].count = values.value_count;
            target.library_values[1].first = values.field_count ? values.fields[0].id : NULL;
            target.library_values[1].stride = sizeof(*values.fields);
            target.library_values[1].count = values.field_count;
        }
        call = (litryn_luajit_call_source){.source = r->document.source,
                                           .authored = r->document.authored,
                                           .source_id = r->document.source_id,
                                           .revision = r->revision,
                                           .source_length = r->source_length};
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
                  .page_number = c->result->page_number,
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = r->operation},
        .invocation = c->report.invocation,
        .identity = c->result->calls.length + 1,
        .registrations = r->registrations,
        .registry = r->registry,
        .binding = r->binding,
        .declared = declared,
        .call = call,
        .names = c->names,
        .values = c->names ? &c->values : NULL};
    memcpy(out->setup.page_label, c->result->page_label, sizeof(out->setup.page_label));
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

static void runtime_refusal(coordinator *c, const litryn_luajit_view *v, bool preparation)
{
    c->report.outcome = preparation ? LITRYN_DOCUMENT_SETUP : LITRYN_DOCUMENT_CALL;
    if (c->use && preparation)
    {
        memcpy(c->report.library, c->use->library, sizeof(c->report.library));
    }
    c->report.runtime = *v;
    litryn_luajit_view *copy = &c->report.runtime;
    const size_t count = minimum(v->diagnostic_length, sizeof(c->report.diagnostic));
    if (count != 0)
    {
        memcpy(c->report.diagnostic, v->diagnostic, count);
    }
    copy->diagnostic_length = count;
    copy->diagnostic_truncated |= count != v->diagnostic_length;
    copy->diagnostic = NULL;
    copy->bytes = NULL;
    copy->content = NULL;
    copy->dependencies = NULL;
    copy->runtime_commit = NULL;
    copy->runtime_version = NULL;
    copy->invocation.registrations = NULL;
    copy->invocation.manifest = NULL;
    copy->invocation.binding.result = NULL;
}

/* Declarations are data: refused before setup runs. */
static void manifest_refusal(coordinator *c, litryn_command_manifest_outcome outcome,
                             litryn_authored_origin origin, const char *message)
{
    c->report.outcome = LITRYN_DOCUMENT_MANIFEST;
    c->report.manifest = outcome;
    c->report.origin = origin;
    c->report.has_origin = true;
    const size_t length = minimum(strlen(message), sizeof(c->report.diagnostic));
    memcpy(c->report.diagnostic, message, length);
    c->report.runtime.diagnostic_length = length;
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

/* A realization refusal at an option or value: located there, with a sentence for its cause and
 * no spelling of any other name. */
static litryn_result located_refusal(coordinator *c, litryn_authored_handle at)
{
    if (c->report.outcome != LITRYN_DOCUMENT_REALIZATION)
    {
        return LITRYN_OK;
    }
    static const char *const typography[] = {
        NULL,
        "this value is out of range for its option",
        "this value has the wrong type for its option",
        "this option is given twice",
        "this command does not take this value for this option",
        "this value needs a font size or measure that is not available here",
        "this value leaves the exact number range",
        "this does not belong here",
        "no style has this name",
        "this paragraph's first line would start before its start edge: its first-indent is "
        "more negative than its start-indent",
        "this anchor is not placed yet: a figure or group stands on its own lines (anchor: "
        "above), at its column's top or bottom (anchor: top, bottom) or in a page margin (anchor: "
        "outside, inside), a group also in its line (anchor: inline), and a table above",
        "a shape written in text is not placed yet: draw it in an \\artwork and write a "
        "\\group holding the artwork's name in the text",
        "an object in its line is not placed in a heading, caption, note or a table's header or "
        "footer row yet: write it in a paragraph or a body row's cell, or on its own lines with "
        "anchor: above",
        "an object at its column's top or bottom, or in a page margin, is not placed from a list, "
        "note, table, heading, caption or paragraph box yet: write it in the story's own text, or "
        "anchor it above",
        "a figure in a page margin has no caption yet: remove the caption, or anchor the figure "
        "above",
        "a superscript or subscript holds no other one",
        "maths is not set here yet: inline maths in a prose script, and an equation in a "
        "heading, caption or prose script; write it in a paragraph",
        "an object written in text does not wrap text yet: its place follows the text's layout; "
        "place it on a page with x and y to wrap it, or leave the wrap out",
        "a line or a text-stroke has one colour, so text in a gradient gives its underline, "
        "overline, strike or text-stroke a paint of its own: underline: (paint: rust)",
        "an image takes width or height, not both: the other follows its proportions; to fill a "
        "box, hold it in a \\group(width:, height:, fit:)",
        "fit, content-align and clip fit a picture to its group's box: write the group's width "
        "and height",
        "this picture has no natural size: its artwork shows nothing with an exact size right of "
        "and below its origin; write the group's width and height",
        "a group's box is its width and its height: write both, or neither for its picture's "
        "natural size",
        "an artwork's use written in text is placed in its line only yet: hold it in a \\group "
        "for another anchor"};
    const litryn_typography_outcome t = c->report.realization.typography_outcome;
    const char *message = (size_t)t < sizeof(typography) / sizeof(typography[0]) && typography[t]
                              ? typography[t]
                              : "this content is refused here";
    litryn_authored_node_info n;
    const litryn_authored_result *authored = c->request->document.authored;
    if (litryn_authored_result_node(authored, at, &n) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_BINDING && t == LITRYN_TYPOGRAPHY_UNSUPPORTED_PROPERTY_VALUE)
    {
        message = "this command has no option of this name";
    }
    else if (n.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT)
    {
        message = "this command takes no value written first, without a name";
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
            c->report.origin = o;
            c->report.has_origin = true;
            const size_t length = minimum(strlen(message), sizeof(c->report.diagnostic));
            memcpy(c->report.diagnostic, message, length);
            c->report.runtime.diagnostic_length = length;
            break;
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
    else if (c->report.outcome == LITRYN_DOCUMENT_REALIZATION)
    {
        from = c->report.realization.authored_subject;
    }
    size_t visits = 0;
    litryn_authored_handle island;
    litryn_authored_node_info n;
    if (!litryn_authored_handle_is_valid(from))
    {
        return LITRYN_OK;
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
            const char *message = litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_NESTED_LUA);
            c->report.origin = o;
            c->report.has_origin = true;
            const size_t length = minimum(strlen(message), sizeof(c->report.diagnostic));
            memcpy(c->report.diagnostic, message, length);
            c->report.runtime.diagnostic_length = length;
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
        runtime_refusal(c, &view, true);
    }
    return LITRYN_OK;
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
        if (node.kind == LITRYN_CONTENT_HEADING || node.kind == LITRYN_CONTENT_LIST ||
            node.kind == LITRYN_CONTENT_FIGURE || node.kind == LITRYN_CONTENT_TABLE ||
            node.kind == LITRYN_CONTENT_VERBATIM || node.kind == LITRYN_CONTENT_EQUATION ||
            (node.kind == LITRYN_CONTENT_STYLE && node.paragraph_style))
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
    litryn_result s = litryn_vector_append(&c->result->calls, &empty, 1);
    if (s != LITRYN_OK)
    {
        return s;
    }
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
        runtime_refusal(c, &v, false);
        return LITRYN_OK;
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
                "figure or \\block; declare returns: blocks";
            c->report.outcome = LITRYN_DOCUMENT_CALL;
            const size_t length = minimum(sizeof(message) - 1, sizeof(c->report.diagnostic));
            memcpy(c->report.diagnostic, message, length);
            c->report.runtime.diagnostic_length = length;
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

/* Untrusted (LANGUAGE_12 §9a): the call shows as generated Content marked as needing trust, with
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
    const size_t identity = c->result->stand_ins.length + 1;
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
                                    &source, 1, NULL, 0, &outcome, &call)))
    {
        parts[0] = strong;
        parts[1] = blocks ? call : gap;
        parts[2] = call;
        litryn_content_handle root;
        litryn_content_value *value = NULL;
        if (BUILT(litryn_content_sequence(builder, parts, blocks ? 2 : 3, &outcome, &root)) &&
            BUILT(litryn_content_finish(builder, root, &outcome, &value)))
        {
            s = litryn_vector_append(&c->result->stand_ins, &value, 1);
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
    unsigned char spelled[64];
    if (s != LITRYN_OK || last.length > sizeof(spelled))
    {
        return s;
    }
    s = litryn_authored_result_copy_origin(r->document.authored, &last, r->document.source_id,
                                           r->document.source, spelled);
    const size_t at =
        s == LITRYN_OK
            ? litryn_command_manifest_find(manifest, (litryn_command_bytes){spelled, last.length})
            : SIZE_MAX;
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
    if (segments == 1)
    {
        s = value_command(c, c->declared, construct.name, segments, value, returns, takes, &found);
        /* Untrusted nothing is prepared: a call is known by its declaration alone. */
        *known = r->untrusted ? found : *known;
        return s;
    }
    *known = false;
    litryn_publishing_view graph = {0};
    if (segments != 2 || !r->document.publishing)
    {
        return LITRYN_OK;
    }
    s = litryn_publishing_get(r->document.publishing, &graph);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_authored_origin qualifier;
    s = litryn_authored_result_name_segment(r->document.authored, construct.name, 0, &qualifier);
    if (s != LITRYN_OK)
    {
        return s;
    }
    char name[LITRYN_PUBLISHING_ID_BYTES] = {0};
    if (qualifier.length >= sizeof(name))
    {
        return LITRYN_OK;
    }
    s = litryn_authored_result_copy_origin(r->document.authored, &qualifier, r->document.source_id,
                                           r->document.source, name);
    for (size_t i = 0; s == LITRYN_OK && i < graph.use_count; ++i)
    {
        if (strcmp(graph.uses[i].library, name))
        {
            continue;
        }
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
        /* A library with neither helpers nor Lua commands has nothing to call. */
        if (!litryn_authored_handle_is_valid(library.setup) &&
            !litryn_command_manifest_has_lua(library.manifest))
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
                                  litryn_content_handle handle, unsigned depth, char *title,
                                  size_t *length, litryn_authored_origin *first)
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
            litryn_semantic_title_append(title, length, (const char *)bytes,
                                         minimum(count, LITRYN_SEMANTIC_TITLE_BYTES - 1));
        }
        return s;
    }
    if (node.kind == LITRYN_CONTENT_AUTHORED || node.kind == LITRYN_CONTENT_FORWARD)
    {
        const litryn_content_document_context *d = &c->request->document;
        return litryn_semantic_title(d->source, d->source_id, d->authored, node.reference.content,
                                     title, length, first);
    }
    for (size_t i = 0; s == LITRYN_OK && i < node.child_count; ++i)
    {
        litryn_content_handle child;
        s = litryn_content_child(value, handle, i, &child);
        if (s == LITRYN_OK)
        {
            s = native_title(c, value, child, depth + 1, title, length, first);
        }
    }
    return s;
}

static litryn_result collect_generated(coordinator *c, const litryn_assembly_event *e)
{
    semantic_pass *pass = c->pass;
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
    if (node.kind == LITRYN_CONTENT_REF || node.kind == LITRYN_CONTENT_LINK)
    {
        litryn_semantic_reference r = {.origin = calling.whole,
                                       .target = calling.whole,
                                       .story = pass->story,
                                       .generated = true,
                                       .link = node.kind == LITRYN_CONTENT_LINK};
        /* A link's `to` is an id, or an address when it is a String. */
        if (litryn_content_setting_find(v, e->native, "to", &found) &&
            found.kind != LITRYN_CONTENT_SETTING_STRING)
        {
            memcpy(r.label, found.text, found.text_length);
        }
        else
        {
            r.url = true;
        }
        return litryn_vector_append(&pass->out->references, &r, 1);
    }
    if (node.kind != LITRYN_CONTENT_HEADING && node.kind != LITRYN_CONTENT_FIGURE &&
        node.kind != LITRYN_CONTENT_CAPTION && node.kind != LITRYN_CONTENT_TABLE &&
        node.kind != LITRYN_CONTENT_EQUATION)
    {
        return LITRYN_OK;
    }
    const bool heading = node.kind == LITRYN_CONTENT_HEADING;
    const bool table = node.kind == LITRYN_CONTENT_TABLE;
    /* An equation counts among the authored ones, in logical order, and has no title. */
    const bool equation = node.kind == LITRYN_CONTENT_EQUATION;
    litryn_semantic_entry entry = {.kind = heading    ? LITRYN_SEMANTIC_HEADING
                                           : table    ? LITRYN_SEMANTIC_TABLE
                                           : equation ? LITRYN_SEMANTIC_EQUATION
                                           : node.kind == LITRYN_CONTENT_FIGURE
                                               ? LITRYN_SEMANTIC_FIGURE
                                               : LITRYN_SEMANTIC_CAPTION,
                                   /* Generated headings and tables are listed, as in source. */
                                   .listed = heading || table,
                                   .node = litryn_authored_handle_null(),
                                   .origin = calling.whole,
                                   .story = pass->story,
                                   .level = node.heading_level,
                                   .reading = pass->reading,
                                   .non_printing = pass->non_printing,
                                   .generated = true,
                                   .occurrence = e->occurrence};
    /* Its own `numbering:` and `start:`; the finishing pass numbers it (LANGUAGE_12 §8). */
    if (litryn_content_setting_find(v, e->native, "numbering", &found) &&
        !litryn_semantic_numbering_read((const char *)found.text, found.text_length,
                                        found.kind == LITRYN_CONTENT_SETTING_STRING,
                                        &entry.numbering))
    {
        entry.numbering = (litryn_semantic_numbering){0};
    }
    if (litryn_content_setting_find(v, e->native, "start", &found) &&
        found.quantity.kind == LITRYN_QUANTITY_SCALAR && !found.quantity.as.scalar.negative &&
        found.quantity.as.scalar.denominator == 1 && found.quantity.as.scalar.numerator >= 1 &&
        found.quantity.as.scalar.numerator <= 99999)
    {
        entry.start = (unsigned)found.quantity.as.scalar.numerator;
    }
    if (litryn_content_setting_find(v, e->native, "id", &found))
    {
        memcpy(entry.label, found.text, found.text_length);
    }
    if ((table || equation) && litryn_content_setting_find(v, e->native, "style", &found) &&
        found.text_length < sizeof(entry.style))
    {
        /* For its `for: \\table` or `for: \\equation` counter. */
        memcpy(entry.style, found.text, found.text_length);
    }
    size_t length = 0;
    /* A table's title is its caption's (LANGUAGE_12 §8). */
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
            s = native_title(c, v, child, 0, entry.title, &length, &entry.text_origin);
        }
    }
    if (!table && !equation && node.kind != LITRYN_CONTENT_CAPTION)
    {
        s = native_title(c, v, e->native, 0, entry.title, &length, &entry.text_origin);
    }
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
                s = litryn_semantic_read_reference(d->source, d->source_id, d->authored, e.node,
                                                   pass->story, &present, &r);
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
                    s = litryn_vector_append(&pass->out->entries, entry, 1);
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
        c->report.outcome = LITRYN_DOCUMENT_CONTEXT;
        return LITRYN_OK;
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
        c->report.runtime.diagnostic_length = litryn_composition_explain(
            &c->report.composition, c->report.diagnostic, sizeof(c->report.diagnostic));
        return LITRYN_OK;
    }
    c->result->composition = c->report.composition.spec;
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
        manifest_refusal(c, declared.outcome, declared.origin, declared.message);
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
            const size_t length = minimum(sizeof(message) - 1, sizeof(c->report.diagnostic));
            memcpy(c->report.diagnostic, message, length);
            c->report.runtime.diagnostic_length = length;
            return LITRYN_OK;
        }
        if (!known)
        {
            c->report.outcome = LITRYN_DOCUMENT_UNKNOWN_COMMAND;
            return LITRYN_OK;
        }
        c->returns = returns;
        if (returns == LITRYN_COMMAND_RETURNS_VALUE || returns == LITRYN_COMMAND_RETURNS_VISUAL)
        {
            /* Its kind decides where it stands, before any Lua (LANGUAGE_12 §9a): a value in an
             * option value; a visual among visuals, which Lua cannot build yet. */
            static const char value_message[] =
                "This command returns a value: it stands in an option value, as in width: "
                "\\name(2)";
            static const char visual_message[] =
                "This command returns a visual, which no Lua constructor builds yet";
            const char *message =
                returns == LITRYN_COMMAND_RETURNS_VALUE ? value_message : visual_message;
            c->report.outcome = LITRYN_DOCUMENT_CALL;
            const size_t length = minimum(strlen(message), sizeof(c->report.diagnostic));
            memcpy(c->report.diagnostic, message, length);
            c->report.runtime.diagnostic_length = length;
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
                const size_t length = minimum(sizeof(message) - 1, sizeof(c->report.diagnostic));
                memcpy(c->report.diagnostic, message, length);
                c->report.runtime.diagnostic_length = length;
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
                const size_t length = minimum(sizeof(message) - 1, sizeof(c->report.diagnostic));
                memcpy(c->report.diagnostic, message, length);
                c->report.runtime.diagnostic_length = length;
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
    char page_label[64] = {0};
    litryn_document_report initial = {.setup = litryn_authored_handle_null(),
                                      .invocation = litryn_authored_handle_null(),
                                      .identity = {.evaluation = r->identity,
                                                   .revision = r->revision,
                                                   .source_id = r->document.source_id,
                                                   .source_length = r->source_length,
                                                   .setup = litryn_authored_handle_null(),
                                                   .story_content = litryn_authored_handle_null()},
                                      .call = SIZE_MAX};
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
                memcpy(page_label, publishing.pages[page].label, sizeof(page_label));
            }
        }
        initial.identity.story_source = r->document.source;
        initial.identity.story_authored = r->document.authored;
        initial.identity.story_content = body;
        memcpy(initial.identity.story_id, publishing.stories[r->document.story].id,
               sizeof(initial.identity.story_id));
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
    memcpy(result->page_label, page_label, sizeof(page_label));
    coordinator c = {.request = r,
                     .result = result,
                     .report = initial,
                     .pass = pass,
                     .allocator = {.user = result, .allocate = allocate, .deallocate = release}};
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

litryn_result litryn_document_evaluate(litryn_allocator allocator, const litryn_document_request *r,
                                       litryn_document_report *out)
{
    return run(allocator, r, NULL, out);
}

struct litryn_document_semantics
{
    litryn_allocator allocator;
    size_t references, calls;
    litryn_semantic_index index;
};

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
        /* The same styles number what calls generate. */
        s = litryn_vector_append(&held->index.styles, authored->styles.data,
                                 authored->styles.length);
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
    semantic_pass pass = {.out = &held->index, .authored = authored, .seen = seen};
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
            litryn_document_report report;
            const size_t before = pass.calls;
            s = run(allocator, &request, &pass, &report);
            complete = s == LITRYN_OK && report.outcome == LITRYN_DOCUMENT_EVALUATED &&
                       debit_semantics(&request.limits, &report.work, pass.calls - before);
            continue;
        }
        for (; s == LITRYN_OK && entry < authored->entries.length && entries[entry].story == story;
             ++entry)
        {
            s = litryn_vector_append(&held->index.entries, &entries[entry], 1);
        }
        for (; s == LITRYN_OK && reference < authored->references.length &&
               references[reference].story == story;
             ++reference)
        {
            s = litryn_vector_append(&held->index.references, &references[reference], 1);
        }
    }
    litryn_deallocate(allocator, seen, seen_bytes, _Alignof(bool));
    /* A list too deep in the source stays a located issue; a generated one refused above. */
    const litryn_semantic_issue *issues = authored->issues.data;
    for (size_t i = 0; s == LITRYN_OK && complete && i < authored->issues.length; ++i)
    {
        if (issues[i].kind == LITRYN_SEMANTIC_LIST_DEPTH)
        {
            s = litryn_vector_append(&held->index.issues, &issues[i], 1);
        }
    }
    if (s == LITRYN_OK && complete)
    {
        s = litryn_semantic_index_finish(&held->index, false);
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

const litryn_content_value *litryn_document_stand_in(const litryn_document_result *r, size_t index)
{
    return r && index < r->stand_ins.length
               ? ((litryn_content_value *const *)r->stand_ins.data)[index]
               : NULL;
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

litryn_result litryn_document_environment(const litryn_document_result *r, litryn_luajit_view *out)
{
    if (r == NULL || r->prepared == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_luajit_get(r->prepared, out);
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
