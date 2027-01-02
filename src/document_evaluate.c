#include "document_evaluate.h"
#include "authored_reuse.h"
#include "authored_value.h"
#include "command_names.h"
#include "evaluated_view.h"
#include "library.h"
#include "litryn/vector.h"
#include "page_answers.h"
#include "semantic_showing.h"
#include "space_kind.h"
#include "utf8.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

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
    bool untrusted; /* Its request's. */
    litryn_luajit_result *prepared;
    /* One preparation per used library with a reached call, made on first demand. A call
     * loads only its owner's setup: libraries never share a VM with each other or the
     * document, so isolation and work stay per call. */
    litryn_luajit_result **library_prepared; /* One per graph use, allocated on first need. */
    size_t library_prepared_count;
    litryn_u32 page_number;
    const char *page_label; /* Held whole in `names`, however long; "" for none. */
    litryn_vector calls;    /* litryn_luajit_result *: each call that ran. */
    litryn_vector left_out; /* litryn_semantic_issue: options outside the text, left out. */
    litryn_held_text names; /* The story's id and its page's label. */
    litryn_content_realization *realized;
    bool driven; /* litryn_document_driven */
    /* The view whose realization the driver made it from: its identity and story
     * (litryn_document_driven_from). */
    litryn_evaluated_identity driven_from;
    litryn_authored_handle driven_story;
};

/* An evaluation's rounds: the request each is made for, with the calls standing in so far, by node
 * (litryn_content_stand_in), those it was asked with among them; what the text's change touched,
 * with the ones found since among it (litryn_edit_range); and the graph read without the options
 * left out so far, with why (litryn_semantic_issue).
 * `changed`: this round found something. `never`: where what nothing can stand in for is refused.
 */
typedef struct evaluation_rounds
{
    litryn_allocator allocator;
    const litryn_document_request *asked;
    litryn_document_request request;
    litryn_vector standing, touched, left;
    /* As the request holds them: `standing`, the caller's own until another is found. */
    litryn_content_stand_ins stand_ins;
    litryn_publishing *reading; /* NULL: the graph asked with. */
    bool changed, has_never;
    litryn_authored_origin never;
    size_t evaluations;
} evaluation_rounds;

/* What a walk of texts in their order knows of the calls not run to their end (SCRIPTING "Limits of
 * one call"): the commands no more calls of which are run (const char *); and of the parts being
 * read anew, as the last collection had them (litryn_semantic_stopped), `were`, each such call no
 * edit touched since, and `told`, each that met a limit, its words NULL where an edit touched it.
 */
typedef struct stopped_calls
{
    litryn_vector commands, were, told;
} stopped_calls;

typedef struct coordinator
{
    evaluation_rounds *rounds; /* Whose round this is. */
    const litryn_document_request *request;
    litryn_document_result *result;
    litryn_allocator allocator;
    litryn_document_report report;
    /* The story's, or the one a walk of its last realization asks its calls of (`walking`). */
    litryn_content_assembly *assembly;
    litryn_semantic_showing *showing; /* Of a walk for what a part shows (show_part): that. */
    /* `stops`: the calls are reached in the order of the texts, so that one's limit is met once for
     * all of its command's after it; `command`, the reached one's (litryn_semantic_stopped). */
    stopped_calls stopped;
    litryn_spelling command;
    bool walking, stops;
    bool unlimited;  /* litryn_document_totals_unlimited, asked once of the request. */
    bool qualified;  /* `use`'s call names its library; false in the library's artwork. */
    unsigned capped; /* Which of the document's limits cap the call to run, 1 << each. */
    const litryn_content_assembly *refusing; /* The one a refusal's calls are numbered by. */
    litryn_vector bindings;
    /* The stand-ins supplied (litryn_content_value *), and the names their problems label. */
    litryn_vector stand_ins;
    litryn_held_text labels;
    const litryn_command_manifest *declared; /* This document's commands, for its own calls: */
    litryn_command_manifest *collected;      /* the graph's, or without one, these. */
    litryn_command_returns returns;   /* What the call being evaluated declares it returns. */
    const litryn_publishing_use *use; /* The library owning the current call, else NULL. */
    size_t use_index;
    /* The document's shared values, read by call arguments; NULL without a publishing graph. */
    litryn_publishing_names scope;
    /* A library's list an argument names: its items read the library's own values. */
    litryn_publishing_names library_scope;
    const litryn_quantity_names *names;
    litryn_command_values values; /* The scope's colours, paints, outlines and lists. */
    /* Of the helpers the current call runs with: that they did not run, and why; and whether the
     * document's were told (tell_helpers). */
    bool unprepared, helpers_told;
    const char *unprepared_words;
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

bool litryn_document_totals_unlimited(const litryn_document_limits *l)
{
    const litryn_content_realize_limits *f = &l->flow;
    return l->calls == SIZE_MAX && l->storage_bytes == SIZE_MAX && l->payload_bytes == SIZE_MAX &&
           l->table_entries == SIZE_MAX && l->instructions == UINT64_MAX &&
           l->native_operations == UINT64_MAX && l->binding_visits == SIZE_MAX &&
           l->binding_bytes == SIZE_MAX && l->graph_nodes == SIZE_MAX &&
           l->graph_edges == SIZE_MAX && l->graph_bytes == SIZE_MAX && f->visits == SIZE_MAX &&
           f->inspected_bytes == SIZE_MAX && f->records == SIZE_MAX &&
           f->logical_bytes == SIZE_MAX && f->storage_bytes == SIZE_MAX &&
           f->persistent_empty == SIZE_MAX;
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
        .identity = (litryn_u64)c->report.call + 1,
        .binding = r->binding,
        .declared = declared,
        .call = call,
        .names = c->names,
        .values = c->names ? &c->values : NULL};
    out->setup.page_label = c->result->page_label;
    out->setup.page_label_length = strlen(c->result->page_label);
    c->capped = 0;
#define CAP(field, target, cause) \
    do \
    { \
        if (w->field >= l->field) \
            return limit(c, cause); \
        if (l->field - w->field < out->target) \
        { \
            out->target = l->field - w->field; \
            c->capped |= 1u << (cause); \
        } \
    } while (0)
    CAP(payload_bytes, setup.limits.payload_bytes, LITRYN_DOCUMENT_LIMIT_PAYLOAD);
    CAP(table_entries, setup.limits.table_entries, LITRYN_DOCUMENT_LIMIT_TABLE);
    CAP(binding_bytes, binding.bytes, LITRYN_DOCUMENT_LIMIT_BINDING);
    CAP(binding_visits, binding.visits, LITRYN_DOCUMENT_LIMIT_BINDING);
    CAP(graph_nodes, setup.limits.content.nodes, LITRYN_DOCUMENT_LIMIT_GRAPH);
    CAP(graph_edges, setup.limits.content.edges, LITRYN_DOCUMENT_LIMIT_GRAPH);
    CAP(graph_bytes, setup.limits.content.text_bytes, LITRYN_DOCUMENT_LIMIT_GRAPH);
    CAP(instructions, setup.limits.instructions, LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS);
    CAP(native_operations, setup.limits.native_operations, LITRYN_DOCUMENT_LIMIT_NATIVE);
#undef CAP
    return true;
}

/* The document's limit a call stopped at, which had less left of it than a call may take, or
 * NONE. */
static litryn_document_limit stopped_at(const coordinator *c, const litryn_luajit_view *v)
{
    litryn_document_limit at = LITRYN_DOCUMENT_LIMIT_NONE;
    switch (v->outcome)
    {
        case LITRYN_LUAJIT_PAYLOAD_LIMIT:
            at = LITRYN_DOCUMENT_LIMIT_PAYLOAD;
            break;
        case LITRYN_LUAJIT_INSTRUCTION_LIMIT:
            at = LITRYN_DOCUMENT_LIMIT_INSTRUCTIONS;
            break;
        case LITRYN_LUAJIT_NATIVE_LIMIT:
            at = LITRYN_DOCUMENT_LIMIT_NATIVE;
            break;
        case LITRYN_LUAJIT_CONTENT_ERROR:
            at = v->content_outcome == LITRYN_CONTENT_TABLE_LIMIT ? LITRYN_DOCUMENT_LIMIT_TABLE
                 : v->content_outcome == LITRYN_CONTENT_NODE_LIMIT ||
                         v->content_outcome == LITRYN_CONTENT_EDGE_LIMIT ||
                         v->content_outcome == LITRYN_CONTENT_TEXT_LIMIT
                     ? LITRYN_DOCUMENT_LIMIT_GRAPH
                     : at;
            break;
        case LITRYN_LUAJIT_COMMAND_ERROR:
            at = v->invocation.binding.outcome == LITRYN_COMMAND_LIMIT
                     ? LITRYN_DOCUMENT_LIMIT_BINDING
                     : at;
            break;
        default:
            break;
    }
    return c->capped & 1u << at ? at : LITRYN_DOCUMENT_LIMIT_NONE;
}

static void account(coordinator *c, const litryn_luajit_view *v)
{
    litryn_document_work *w = &c->result->work;
    /* Every increment was admitted by the remaining allowance before execution. */
    w->payload_bytes += v->work.source_bytes;
    w->instructions += v->work.hook_polls;
    w->native_operations += v->work.native_operations;
    w->table_entries += v->work.table_entries;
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
        case LITRYN_TYPOGRAPHY_ALIGN_ANCHOR:
            return LITRYN_PUBLISHING_HINT_ALIGN_ANCHOR;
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

static litryn_result unknown_refused(coordinator *c, litryn_authored_handle call,
                                     litryn_authored_origin at);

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
    /* Text its flow refuses where it stands (a shared value's blank line in a heading): at what
     * holds it. */
    const bool misplaced =
        !t && x->has_occurrence && x->outcome == LITRYN_CONTENT_REALIZE_UNSUPPORTED_TEXT;
    if (misplaced && !litryn_authored_handle_is_valid(at))
    {
        hint = LITRYN_PUBLISHING_HINT_MISPLACED;
        at = x->subject.owner.domain == LITRYN_FLOW_AUTHORED ? x->subject.authored : at;
    }
    if (!litryn_authored_handle_is_valid(at))
    {
        /* What a call's Lua made, refused where its spelling was read or it is set: at the call. */
        litryn_assembly_call entry;
        if ((t || misplaced) && x->has_occurrence && c->refusing &&
            litryn_content_assembly_call(c->refusing, x->subject.call, &entry) == LITRYN_OK)
        {
            located(c, entry.whole, hint);
        }
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    const litryn_authored_result *authored = c->request->document.authored;
    if (litryn_authored_result_node(authored, at, &n) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    /* A String holding bytes that are not text is that value's error, at its first run (3380). */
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
    for (size_t i = 0; t == LITRYN_TYPOGRAPHY_INVALID_AUTHORED_STRUCTURE && i < n.issue_count; ++i)
    {
        /* What lowering found in it, which is listed (3330): the same problem. */
        litryn_authored_issue issue;
        const litryn_result found = litryn_authored_result_issue(authored, at, i, &issue);
        if (found != LITRYN_OK)
        {
            return found;
        }
        hint = issue.domain == LITRYN_AUTHORED_ISSUE_LOWERING
                   ? litryn_publishing_lowering_hint(issue.code)
                   : hint;
    }
    litryn_authored_origin o;
    const litryn_result read = litryn_authored_result_whole(authored, at, &o);
    if (read != LITRYN_OK)
    {
        return read;
    }
    located(c, o, left_out_hint(c, o, hint));
    return unknown_refused(c, at, o);
}

/* Assembly or realization refused because a \\lua island stands in an option's value: only the
 * file root holds one. Located at the island, with the sentence a field's gets; found only on
 * refusal, from the refused node. */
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
    if (!litryn_authored_handle_is_valid(from))
    {
        return located_refusal(c, from);
    }
    if (!lua_below(r->document.authored, from, 0, &visits, &island))
    {
        return located_refusal(c, from);
    }
    litryn_authored_origin o;
    const litryn_result read = litryn_authored_result_whole(r->document.authored, island, &o);
    if (read != LITRYN_OK)
    {
        return read;
    }
    located(c, o, LITRYN_PUBLISHING_HINT_NESTED_LUA);
    return LITRYN_OK;
}

/* Retain why Lua refused a call, never its old location or a borrowed result. The current
 * binder and coordinator locate it again, including after edits before the call. */
static litryn_publishing_lua_error failure_of(const litryn_luajit_view *v)
{
    return (litryn_publishing_lua_error){.message =
                                             v->diagnostic ? (const char *)v->diagnostic : "",
                                         .length = v->diagnostic_length,
                                         .outcome = v->outcome,
                                         .invocation = v->invocation.outcome,
                                         .content = v->content_outcome};
}

static litryn_luajit_view held_failure(const litryn_publishing_lua_text *text)
{
    const litryn_publishing_lua_error *e = &text->error;
    return (litryn_luajit_view){.diagnostic = (const unsigned char *)e->message,
                                .diagnostic_length = e->length,
                                .outcome = (litryn_luajit_outcome)e->outcome,
                                .invocation.outcome = (litryn_luajit_command_outcome)e->invocation,
                                .content_outcome = (litryn_content_outcome)e->content,
                                .page_label = text->page_label,
                                .page_field = text->page_field};
}

/* What refused a call says why, held, a control character in it a space. */
static litryn_result refused_words(coordinator *c, const litryn_luajit_view *v, const char **out)
{
    char *words = NULL;
    *out = "";
    const litryn_result s = v->diagnostic_length
                                ? litryn_held_text_make(&c->labels, v->diagnostic_length, &words)
                                : LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < v->diagnostic_length; ++i)
    {
        const unsigned char b = v->diagnostic[i];
        words[i] = b < 0x20 || b == 0x7f ? ' ' : (char)b;
    }
    *out = s == LITRYN_OK && words ? words : *out;
    return s;
}

/* The document's helpers that did not run are one problem, where they are written, unless what is
 * wrong there is told already: its calls stand as their bytes without one of their own. */
static litryn_result tell_helpers(coordinator *c)
{
    const litryn_authored_result *authored = c->request->document.authored;
    litryn_semantic_issue issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                   .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                           (unsigned)LITRYN_PUBLISHING_HINT_LUA_HELPERS};
    bool told = false;
    c->helpers_told = true;
    litryn_result s = litryn_authored_result_whole(authored, c->report.setup, &issue.origin);
    s = s == LITRYN_OK
            ? litryn_authored_told_within(c->allocator, authored, c->report.setup, false, &told)
            : s;
    if (s != LITRYN_OK || told)
    {
        return s;
    }
    s = litryn_held_text_copy(&c->result->names, c->unprepared_words, &issue.label);
    return s == LITRYN_OK ? litryn_vector_append(&c->result->left_out, &issue, 1) : s;
}

/* The helpers `v` ran, or, where they did not, why not: no call runs with them. */
static litryn_result prepared(coordinator *c, const litryn_luajit_view *v)
{
    c->unprepared = v->outcome != LITRYN_LUAJIT_PREPARED;
    c->unprepared_words = "";
    return c->unprepared ? refused_words(c, v, &c->unprepared_words) : LITRYN_OK;
}

static litryn_result prepare(coordinator *c, litryn_luajit_result **slot)
{
    litryn_publishing_lua_values *values = c->request->document.lua_values;
    c->unprepared = false;
    litryn_publishing_lua_text setup = {.library = c->use ? c->use->library : ""};
    if (litryn_publishing_lua_frozen(values))
    {
        const litryn_result read = litryn_publishing_lua_content(values, &setup);
        if (read != LITRYN_OK || !setup.error.message)
        {
            return read;
        }
        const litryn_luajit_view failure = held_failure(&setup);
        return prepared(c, &failure);
    }
    litryn_luajit_command_request call;
    if (!operation_remaining(c, &call))
    {
        return LITRYN_OK;
    }
    const litryn_luajit_setup_request request = {.setup = call.setup,
                                                 .identity = c->request->identity};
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
    const litryn_document_limit at = stopped_at(c, &view);
    if (at != LITRYN_DOCUMENT_LIMIT_NONE)
    {
        (void)limit(c, at);
        return LITRYN_OK;
    }
    s = prepared(c, &view);
    if (s == LITRYN_OK && c->unprepared && litryn_publishing_lua_recording(values))
    {
        setup.error = failure_of(&view);
        s = litryn_publishing_lua_content(values, &setup);
    }
    return s;
}

/* What was prepared before, in `slot`. */
static litryn_result prepared_before(coordinator *c, const litryn_luajit_result *slot)
{
    litryn_luajit_view view;
    const litryn_result s = litryn_luajit_get(slot, &view);
    return s == LITRYN_OK ? prepared(c, &view) : s;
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

/* Whether node `at` of a call's result is a block: a heading, list, figure or paragraph-scope
 * style. */
static bool is_block(const litryn_content_value *value, litryn_content_handle at,
                     const litryn_content_node *node)
{
    /* A figure in a page margin stands in its line, as a group there does (LANGUAGE §5). */
    litryn_content_setting anchor;
    const bool margin_figure = node->kind == LITRYN_CONTENT_FIGURE &&
                               litryn_content_setting_find(value, at, "anchor", &anchor) &&
                               ((anchor.text_length == 7 && !memcmp(anchor.text, "outside", 7)) ||
                                (anchor.text_length == 6 && !memcmp(anchor.text, "inside", 6)));
    if (node->kind == LITRYN_CONTENT_HEADING || node->kind == LITRYN_CONTENT_LIST ||
        (node->kind == LITRYN_CONTENT_FIGURE && !margin_figure) ||
        node->kind == LITRYN_CONTENT_TABLE || node->kind == LITRYN_CONTENT_VERBATIM ||
        node->kind == LITRYN_CONTENT_EQUATION || node->kind == LITRYN_CONTENT_QUOTE ||
        node->kind == LITRYN_CONTENT_CONTENTS || node->kind == LITRYN_CONTENT_ENDNOTES ||
        (node->kind == LITRYN_CONTENT_STYLE && node->paragraph_style))
    {
        return true;
    }
    /* A visual anchored on lines of its own (a figure's picture is its figure's). */
    litryn_content_handle text;
    const unsigned char *spelling = NULL;
    size_t length = 0;
    return node->kind == LITRYN_CONTENT_VISUAL &&
           litryn_content_child(value, at, 0, &text) == LITRYN_OK &&
           litryn_content_bytes(value, text, &spelling, &length) == LITRYN_OK &&
           block_anchored(spelling, length);
}

/* Whether a call's result holds a block where the call stands: one in the body of a note stands
 * there, where blocks may (LANGUAGE "Where blocks stand"). A value's nodes come after those they
 * hold, its root last, so each is read once however many hold it. */
static litryn_result holds_blocks(coordinator *c, const litryn_content_value *value, bool *out)
{
    *out = false;
    litryn_content_handle at = litryn_content_root(value);
    const size_t count = at.index + 1;
    bool *stands = NULL; /* Where the call does, by node. */
    litryn_result s =
        litryn_allocate(c->allocator, count * sizeof(*stands), _Alignof(bool), (void **)&stands);
    if (s != LITRYN_OK)
    {
        return s;
    }
    memset(stands, 0, count * sizeof(*stands));
    stands[at.index] = true;
    for (at.index = count; s == LITRYN_OK && !*out && at.index-- > 0;)
    {
        if (!stands[at.index])
        {
            continue;
        }
        if (c->result->work.binding_visits == c->request->limits.binding_visits)
        {
            (void)limit(c, LITRYN_DOCUMENT_LIMIT_BINDING);
            break;
        }
        ++c->result->work.binding_visits;
        litryn_content_node node;
        s = litryn_content_inspect(value, at, &node);
        *out = s == LITRYN_OK && is_block(value, at, &node);
        const bool note = s != LITRYN_OK || node.kind == LITRYN_CONTENT_FOOTNOTE ||
                          node.kind == LITRYN_CONTENT_ENDNOTE;
        for (size_t i = 0; s == LITRYN_OK && !note && i < node.child_count; ++i)
        {
            litryn_content_handle child;
            s = litryn_content_child(value, at, i, &child);
            if (s == LITRYN_OK)
            {
                stands[child.index] = true;
            }
        }
    }
    litryn_deallocate(c->allocator, stands, count * sizeof(*stands), _Alignof(bool));
    return s;
}

/* The library owning the current call prepared, once. */
static litryn_result prepare_library(coordinator *c)
{
    litryn_document_result *result = c->result;
    if (!result->library_prepared)
    {
        litryn_publishing_view graph;
        litryn_result s = litryn_publishing_get(c->request->document.publishing, &graph);
        if (s == LITRYN_OK && graph.use_count > SIZE_MAX / sizeof(*result->library_prepared))
        {
            s = LITRYN_ERROR_OVERFLOW;
        }
        if (s == LITRYN_OK)
        {
            s = litryn_allocate(
                result->allocator, graph.use_count * sizeof(*result->library_prepared),
                _Alignof(litryn_luajit_result *), (void **)&result->library_prepared);
        }
        if (s != LITRYN_OK)
        {
            return s;
        }
        memset(result->library_prepared, 0, graph.use_count * sizeof(*result->library_prepared));
        result->library_prepared_count = graph.use_count;
    }
    litryn_luajit_result **slot = &result->library_prepared[c->use_index];
    return *slot ? prepared_before(c, *slot) : prepare(c, slot);
}

/* The document whose command the current call is prepared, once: by a walk of the last realization
 * at the first call that needs it, and by a whole evaluation before any (prepare_calls), unless a
 * walk it follows, refused, had. */
static litryn_result prepare_document(coordinator *c)
{
    if (c->result->prepared)
    {
        return prepared_before(c, c->result->prepared);
    }
    litryn_result s = litryn_publishing_setup(c->request->document.publishing,
                                              c->request->document.authored, &c->report.setup);
    s = s == LITRYN_OK ? prepare(c, &c->result->prepared) : s;
    return s == LITRYN_OK && c->unprepared && !c->helpers_told ? tell_helpers(c) : s;
}

/* The call asked for as written: the text its source bytes show, each run that is no text one
 * U+FFFD, as authored text shows one (LANGUAGE "Problems and their stand-ins"). */
typedef struct written_call
{
    litryn_authored_origin whole;
    litryn_vector text;
} written_call;

/* Text as its bytes show it. */
static litryn_result text_shown(litryn_vector *text)
{
    const unsigned char *bytes = text->data;
    size_t at = litryn_utf8_text_length(bytes, text->length);
    if (at == text->length)
    {
        return LITRYN_OK;
    }
    litryn_vector shown;
    litryn_result s = litryn_vector_init(&shown, text->allocator, 1, 1);
    s = s == LITRYN_OK ? litryn_vector_append(&shown, bytes, at) : s;
    while (s == LITRYN_OK && at < text->length)
    {
        const unsigned char *piece;
        size_t count;
        at += litryn_utf8_shown_at(bytes + at, text->length - at, &piece, &count);
        s = litryn_vector_append(&shown, piece, count);
    }
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&shown);
        return s;
    }
    litryn_vector_destroy(text);
    *text = shown;
    return LITRYN_OK;
}

static litryn_result written_read(coordinator *c, written_call *out)
{
    const litryn_content_document_context *d = &c->request->document;
    *out = (written_call){0};
    litryn_result s = litryn_vector_init(&out->text, c->allocator, 1, 1);
    s = s == LITRYN_OK
            ? litryn_authored_result_whole(d->authored, c->report.invocation, &out->whole)
            : s;
    if (s != LITRYN_OK || !out->whole.length)
    {
        return s != LITRYN_OK ? s : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    s = litryn_vector_reserve_exact(&out->text, out->whole.length);
    if (s == LITRYN_OK)
    {
        s = litryn_authored_result_copy_origin(d->authored, &out->whole, d->source_id, d->source,
                                               out->text.data);
    }
    if (s == LITRYN_OK)
    {
        out->text.length = out->whole.length;
        s = text_shown(&out->text);
    }
    return s;
}

/* The call asked for answered by a stand-in that shows `bytes`, not empty: as a problem's, `issue`
 * the one answering found, or as a call that needs trust. Its provenance names the call as a Lua
 * call's does (whole, name, the one definition), so the editor shows its source; no Lua generator
 * and no binding: it reads no input. */
static litryn_result supply_stand_in(coordinator *c, litryn_authored_origin whole,
                                     litryn_authored_origin name,
                                     const litryn_content_definition *definition,
                                     const unsigned char *bytes, size_t length, bool problem,
                                     const litryn_content_issue *issue)
{
    const litryn_document_request *r = c->request;
    const litryn_content_command provenance = {.identity = (litryn_u64)c->report.call + 1,
                                               .invocation = c->report.invocation,
                                               .whole = whole,
                                               .name = name,
                                               .header = whole,
                                               .definition = *definition};
    litryn_content_builder *builder = NULL;
    const litryn_content_generator generator = {.identity = r->identity,
                                                .source_id = r->document.source_id,
                                                .revision = r->revision,
                                                .source_length = r->source_length,
                                                .site = c->report.invocation,
                                                .whole = whole,
                                                .payload = whole};
    /* A problem's bytes are the document's own, under no limit of what a call may make. */
    const litryn_content_limits own = {.storage_bytes = SIZE_MAX,
                                       .nodes = SIZE_MAX,
                                       .edges = SIZE_MAX,
                                       .text_bytes = SIZE_MAX,
                                       .depth = r->operation.content.depth};
    litryn_result s = litryn_content_builder_create(
        c->allocator, problem ? own : r->operation.content, generator, &builder);
    if (s == LITRYN_OK)
    {
        s = litryn_content_builder_command(builder, &provenance);
    }
    /* Stop at the first refusal. A Content limit is a successful builder call with
     * a non-built outcome and no handle for the following call to consume. */
    const bool blocks = !problem && c->returns == LITRYN_COMMAND_RETURNS_BLOCKS;
    const litryn_content_setting literal = LITRYN_CONTENT_STAND_IN;
    litryn_content_outcome outcome = LITRYN_CONTENT_BUILT;
    litryn_content_handle root;
    litryn_content_handle parts[3];
    litryn_content_handle text;
    if (!problem)
    {
        static const char label[] = "Needs trust";
        if (s == LITRYN_OK)
        {
            s = litryn_content_text(builder, (const unsigned char *)label, sizeof(label) - 1,
                                    &outcome, &text);
        }
        if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
        {
            s = litryn_content_presentation(builder, LITRYN_CONTENT_STRONG, text, NULL, 0, &outcome,
                                            &parts[0]);
        }
        if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
        {
            s = litryn_content_text(builder, (const unsigned char *)" ", 1, &outcome, &parts[1]);
        }
    }
    if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        s = litryn_content_text(builder, bytes, length, &outcome, &text);
    }
    if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        s = litryn_content_native(builder, blocks ? LITRYN_CONTENT_VERBATIM : LITRYN_CONTENT_VERB,
                                  &text, 1, &literal, 1, &outcome, &root);
    }
    if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT && !problem)
    {
        parts[blocks ? 1 : 2] = root;
        s = litryn_content_sequence(builder, parts, blocks ? 2 : 3, &outcome, &root);
    }
    litryn_content_value *value = NULL;
    if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        s = litryn_content_finish(builder, root, &outcome, &value);
    }
    if (s == LITRYN_OK && outcome == LITRYN_CONTENT_BUILT)
    {
        s = litryn_vector_append(&c->stand_ins, &value, 1);
        if (s != LITRYN_OK)
        {
            litryn_content_destroy(value);
        }
        else
        {
            const litryn_assembly_answer answer = {
                .value = value, .problem = problem, .issue = issue};
            s = litryn_content_assembly_supply(c->assembly, &answer);
        }
    }
    litryn_content_builder_destroy(builder);
    if (s == LITRYN_OK && outcome != LITRYN_CONTENT_BUILT)
    {
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_GRAPH);
    }
    return s;
}

/* Untrusted (LANGUAGE §9): the call shows as generated Content marked as needing trust, with
 * its source exactly as written, of the kind it declares: inline, a strong "Needs trust" and the
 * call as `\\verb`; blocks, that label's paragraph and the call as `\\verbatim`. Built natively:
 * generated text, so nothing in it takes a caret, and no input is forwarded. */
static litryn_result stand_in(coordinator *c)
{
    const litryn_authored_result *authored = c->request->document.authored;
    written_call call;
    litryn_result s = written_read(c, &call);
    const litryn_authored_origin whole = call.whole;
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
    const unsigned char *text = call.text.data;
    if (s == LITRYN_OK &&
        (name.start < whole.start || name.start - whole.start > call.text.length ||
         name.length > call.text.length - (name.start - whole.start)))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT; /* A call's name lies at its start, and is text. */
    }
    if (s == LITRYN_OK)
    {
        const litryn_content_definition definition = {.name = text + (name.start - whole.start),
                                                      .name_length = name.length};
        s = supply_stand_in(c, whole, name, &definition, text, call.text.length, false, NULL);
    }
    litryn_vector_destroy(&call.text);
    return s;
}

/* The problem that no command has the name `call` was written with, its label that name: found
 * here, by evaluation alone, and listed by the text it stands in. */
static litryn_result unknown_issue(coordinator *c, const written_call *call,
                                   litryn_content_issue *out)
{
    const unsigned char *bytes = call->text.data;
    size_t name = bytes[0] == '\\' ? 1 : 0;
    while (name < call->text.length &&
           (bytes[name] == '-' || bytes[name] == '_' || bytes[name] == '.' || bytes[name] >= 0x80 ||
            (bytes[name] >= '0' && bytes[name] <= '9') ||
            ((bytes[name] | 0x20) >= 'a' && (bytes[name] | 0x20) <= 'z')))
    {
        ++name;
    }
    *out = (litryn_content_issue){.kind = LITRYN_SEMANTIC_UNKNOWN_COMMAND, .origin = call->whole};
    return litryn_held_text_hold(&c->labels, bytes, name, &out->label);
}

/* A problem in text (LANGUAGE "Problems and their stand-ins"): an invalid region, a construct
 * carrying an issue of its own, which syntax and lowering name, a call in error
 * (litryn_content_stand_in, or, answering it, `found`), or, `unknown`, a call to no command. It
 * stands as its source bytes, a line break or tab read as a space, set as `\\verb` text in a
 * problem mark (the problem colour, underlined). Built natively as a needs-trust stand-in is:
 * generated text, so nothing in it takes a caret, and its provenance names the problem's whole
 * source. */
static litryn_result problem_stand_in(coordinator *c, bool unknown,
                                      const litryn_content_issue *found)
{
    const litryn_content_stand_in *of =
        litryn_content_stand_in_of(&c->request->document, c->report.invocation);
    written_call call;
    litryn_content_issue issue = {0};
    litryn_result s = written_read(c, &call);
    if (s == LITRYN_OK && unknown)
    {
        s = unknown_issue(c, &call, &issue);
    }
    else if (found)
    {
        issue = *found;
        issue.origin = found->origin.length ? found->origin : call.whole;
    }
    if (s == LITRYN_OK)
    {
        static const unsigned char replacement[3] = {0xefu, 0xbfu, 0xbdu};
        const bool blank = of && of->blank;
        const unsigned char *text = call.text.data;
        const litryn_content_definition definition = {.name = text,
                                                      .name_length = call.text.length};
        s = supply_stand_in(c, call.whole, call.whole, &definition, blank ? replacement : text,
                            blank ? sizeof(replacement) : call.text.length, true,
                            unknown || found    ? &issue
                            : of && !of->listed ? &of->issue
                                                : NULL);
    }
    litryn_vector_destroy(&call.text);
    return s;
}

/* A call to a command that is there, in error: the problem `hint`, at `at` or, NULL, at all of the
 * call, `words` saying why. */
static litryn_result call_in_error(coordinator *c, litryn_publishing_hint hint,
                                   const litryn_authored_origin *at, const char *words)
{
    litryn_content_issue issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                  .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)hint,
                                  .label = words};
    issue.origin = at ? *at : issue.origin;
    return problem_stand_in(c, false, &issue);
}

/* Whether a call before this one met a limit of one call, so that no more of its command's are
 * run (SCRIPTING "Limits of one call"). */
static bool command_stopped(const coordinator *c)
{
    const char *const *names = c->stopped.commands.data;
    bool found = false;
    for (size_t i = 0; c->stops && !found && i < c->stopped.commands.length; ++i)
    {
        found = !strcmp(names[i], c->command.bytes);
    }
    return found;
}

/* The words of the limit the reached call met where it was run before: in the last collection, or
 * for another page of a text that repeats. NULL where it was not, or met none. */
static const char *limit_met(const coordinator *c)
{
    const litryn_semantic_stopped *told = c->stopped.told.data;
    const litryn_authored_handle call = c->report.invocation;
    const litryn_page_answers *answers = c->request->document.answers;
    const char *words = answers ? litryn_page_answers_stopped(answers, call) : NULL;
    for (size_t i = 0; !words && i < c->stopped.told.length; ++i)
    {
        words = litryn_authored_handle_equal(told[i].call, call) ? told[i].words : NULL;
    }
    return words;
}

/* The reached call, which stands as its bytes, not run to its end: for the limit its `words` say
 * or, NULL, not run at all. */
static litryn_result call_stopped(coordinator *c, const char *words)
{
    const litryn_semantic_stopped stopped = {
        .call = c->report.invocation, .command = c->command.bytes, .words = words};
    litryn_page_answers *answers = c->request->document.answers;
    const char *name = NULL;
    litryn_result s = c->showing ? litryn_semantic_show_stopped(c->showing, &stopped) : LITRYN_OK;
    if (s == LITRYN_OK && words && c->stops)
    {
        s = litryn_held_text_copy(&c->labels, stopped.command, &name);
        s = s == LITRYN_OK ? litryn_vector_append(&c->stopped.commands, &name, 1) : s;
    }
    s = s == LITRYN_OK && words && answers
            ? litryn_page_answers_stop(answers, c->report.invocation, words)
            : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    return words ? call_in_error(c, LITRYN_PUBLISHING_HINT_LUA_LIMIT, NULL, words)
                 : problem_stand_in(c, false, NULL);
}

/* The call its command's signature or Lua refused (LANGUAGE §9 "Refusals"), which made nothing. */
static litryn_result call_refused(coordinator *c, const litryn_luajit_view *v)
{
    const litryn_command_report *bound = &v->invocation.binding;
    const bool signature = v->outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                           v->invocation.outcome == LITRYN_LUAJIT_COMMAND_BINDING;
    const bool kind = v->outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                      v->invocation.outcome == LITRYN_LUAJIT_COMMAND_RETURN_TYPE;
    /* An option the command does not take is at it, as a built-in command's is. */
    const bool option = signature && bound->outcome == LITRYN_COMMAND_UNKNOWN_INPUT &&
                        litryn_authored_handle_is_valid(bound->subject);
    litryn_authored_origin at;
    const char *words = "";
    litryn_result s =
        option ? litryn_authored_result_whole(c->request->document.authored, bound->subject, &at)
               : LITRYN_OK;
    s = s == LITRYN_OK ? refused_words(c, v, &words) : s;
    if (s == LITRYN_OK && litryn_luajit_limited(v))
    {
        s = call_stopped(c, words);
    }
    else if (s == LITRYN_OK)
    {
        s = call_in_error(c,
                          option      ? LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION
                          : signature ? LITRYN_PUBLISHING_HINT_COMMAND_CALL
                          : kind      ? LITRYN_PUBLISHING_HINT_COMMAND_KIND
                                      : LITRYN_PUBLISHING_HINT_LUA_FAILED,
                          option ? &at : NULL, words);
    }
    litryn_vector *calls = &c->result->calls;
    litryn_luajit_destroy(((litryn_luajit_result **)calls->data)[--calls->length]);
    return s;
}

/* Keep the typed answer of the opening run, or read it with the current bound inputs. */
typedef struct held_call
{
    const coordinator *owner;
    litryn_publishing_lua_text text;
} held_call;

static litryn_result call_content(void *user, const litryn_luajit_view *v,
                                  const litryn_content_value **answer, bool *label)
{
    held_call *call = user;
    const coordinator *c = call->owner;
    const litryn_content_document_context *d = &c->request->document;
    call->text = (litryn_publishing_lua_text){.source = d->source,
                                              .authored = d->authored,
                                              .id = d->source_id,
                                              .whole = v->invocation.whole,
                                              .library = c->use ? c->use->library : "",
                                              .label = c->result->page_label,
                                              .bound = v->invocation.binding.result,
                                              .content = v->content,
                                              .decoration = c->result->page_number != 0,
                                              .page_field = v->page_field,
                                              .page_label = v->page_label};
    if (!answer && !v->content)
    {
        call->text.error = failure_of(v);
    }
    const litryn_result r = litryn_publishing_lua_content(d->lua_values, &call->text);
    if (answer)
    {
        *answer = call->text.content;
        *label = call->text.page_label;
    }
    return r;
}

/* The call run. One that ran and gave nothing the text can hold stands in as its bytes. */
static litryn_result evaluate_call(coordinator *c)
{
    litryn_result s = c->use ? prepare_library(c) : prepare_document(c);
    litryn_luajit_command_request request;
    if (s == LITRYN_OK && c->report.outcome == LITRYN_DOCUMENT_EVALUATED && c->unprepared)
    {
        /* A library's helpers are no bytes of the document's: each of its calls says why. */
        return c->use
                   ? call_in_error(c, LITRYN_PUBLISHING_HINT_LUA_FAILED, NULL, c->unprepared_words)
                   : problem_stand_in(c, false, NULL);
    }
    if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED ||
        !operation_remaining(c, &request))
    {
        return s;
    }
    /* Reserve the owner slot before entering Lua: no callback-local allocation
     * owns an exported result across a later failing vector growth. */
    litryn_luajit_result *empty = NULL;
    s = litryn_vector_append(&c->result->calls, &empty, 1);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_luajit_result **slot =
        (litryn_luajit_result **)c->result->calls.data + c->result->calls.length - 1;
    const bool frozen = litryn_publishing_lua_frozen(c->request->document.lua_values);
    held_call held = {.owner = c};
    if (frozen)
    {
        s = litryn_luajit_read(c->allocator, &request, call_content, &held, slot);
        if (s == LITRYN_OK && !*slot && !held.text.error.message)
        {
            --c->result->calls.length;
            return call_in_error(c, LITRYN_PUBLISHING_HINT_LUA_TRUST, NULL,
                                 "This Lua call has no result from the opening run");
        }
    }
    else
    {
        request.keep_binding = litryn_publishing_lua_recording(c->request->document.lua_values);
        ++c->result->work.replays;
        s = litryn_luajit_replay(
            c->allocator, &request,
            c->use ? c->result->library_prepared[c->use_index] : c->result->prepared, slot);
    }
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_luajit_view v;
    if (*slot)
    {
        s = litryn_luajit_get(*slot, &v);
        if (s != LITRYN_OK)
        {
            return s;
        }
        account(c, &v);
    }
    else
    {
        v = held_failure(&held.text);
    }
    if (v.page_label)
    {
        /* Recorded as what the text asks of the page it stands on. */
        const litryn_page_question label = {.kind = LITRYN_PAGE_LABEL, .from = ""};
        litryn_page_answer answer;
        bool known;
        s = litryn_page_answers_ask(c->request->document.answers, c->request->document.publishing,
                                    request.setup.page_number - 1, &label, &answer, &known);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    const litryn_document_limit at = stopped_at(c, &v);
    if (at != LITRYN_DOCUMENT_LIMIT_NONE)
    {
        (void)limit(c, at);
        return LITRYN_OK;
    }
    if (request.keep_binding && v.invocation.binding.result)
    {
        s = call_content(&held, &v, NULL, NULL);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    if (v.outcome != LITRYN_LUAJIT_EVALUATED)
    {
        return call_refused(c, &v);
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
            static const char message[] =
                "This command returns inline text, but its result holds a heading, list, "
                "figure, \\block or an object anchored above, top or bottom; declare returns: "
                "blocks";
            return call_in_error(c, LITRYN_PUBLISHING_HINT_COMMAND_KIND, NULL, message);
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
    const litryn_assembly_answer answer = {.value = v.content,
                                           .inputs = v.invocation.binding.result,
                                           .bindings = c->bindings.data,
                                           .binding_count = c->bindings.length};
    return litryn_content_assembly_supply(c->assembly, &answer);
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

/* Whether the reached call stands on its own lines. Lowering places such a call directly in its
 * Content, between paragraphs; in a paragraph it stands alone only beside whitespace. A call
 * inside generated Content is placed by what generated it. */
static litryn_result stands_alone(coordinator *c, bool *alone)
{
    const litryn_authored_result *authored = c->request->document.authored;
    const litryn_authored_handle within = c->report.assembly.within;
    *alone = !litryn_authored_handle_is_valid(within);
    if (*alone)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    litryn_result s = litryn_authored_result_node(authored, within, &info);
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
        s = litryn_authored_result_child(authored, within, i, &child);
        if (s != LITRYN_OK)
        {
            return s;
        }
        if (litryn_authored_handle_equal(child, c->report.invocation))
        {
            continue;
        }
        bool blank = false;
        s = litryn_authored_blank_text(c->request->document.source, c->request->document.source_id,
                                       authored, child, &blank);
        if (s != LITRYN_OK || !blank)
        {
            return s;
        }
    }
    *alone = true;
    return LITRYN_OK;
}

/* The command a call names, as its owner declares it: `found` with a Lua body, or a `value` one,
 * which stands in option values alone; else no command has that name. */
typedef struct called_command
{
    bool found, value;
    litryn_command_returns returns;
    litryn_command_takes takes;
} called_command;

/* A call's name as written, its segments joined by `.`, and how many it has. */
static litryn_result call_name(const coordinator *c, litryn_authored_handle call,
                               litryn_spelling *name, size_t *segments,
                               litryn_authored_origin *first)
{
    const litryn_document_request *r = c->request;
    litryn_authored_construct_info construct;
    litryn_result s = litryn_authored_result_construct(r->document.authored, call, &construct);
    s = s == LITRYN_OK ? litryn_authored_result_name_segment_count(r->document.authored,
                                                                   construct.name, segments)
                       : s;
    for (size_t i = 0; s == LITRYN_OK && i < *segments; ++i)
    {
        litryn_authored_origin part;
        char *bytes = NULL;
        s = litryn_authored_result_name_segment(r->document.authored, construct.name, i, &part);
        s = s == LITRYN_OK && i ? litryn_spelling_add(name, ".") : s;
        s = s == LITRYN_OK ? litryn_spelling_extend(name, part.length, &bytes) : s;
        s = s == LITRYN_OK ? litryn_authored_result_copy_origin(r->document.authored, &part,
                                                                r->document.source_id,
                                                                r->document.source, bytes)
                           : s;
        *first = i ? *first : part;
    }
    return s;
}

/* Routes a call to its owner. `\\note` is the document's; `\\house.note` is
 * the library the document declared as `house`, and only that one: nothing falls through. A call
 * is known by its declaration alone, so no Lua of its owner has run. Without a graph the document
 * uses no library. */
static litryn_result route_call(coordinator *c, litryn_authored_handle call, called_command *out)
{
    const litryn_publishing *graph = c->request->document.publishing;
    c->use = NULL;
    *out = (called_command){0};
    litryn_spelling name;
    litryn_spelling_init(&name, c->result->allocator);
    litryn_authored_origin first = {0};
    size_t segments = 0;
    litryn_result s = call_name(c, call, &name, &segments, &first);
    /* `\\note` in a library's artwork is that library's, as `\\house.note` is (LANGUAGE §7). */
    const char *in_library = s == LITRYN_OK && segments == 1 && graph
                                 ? litryn_publishing_library_at(graph, first)
                                 : NULL;
    litryn_command_manifest_entry entry;
    bool found = false;
    if (s == LITRYN_OK && graph && (in_library || segments > 1))
    {
        litryn_publishing_view view;
        size_t use;
        s = litryn_publishing_get(graph, &view);
        found = s == LITRYN_OK &&
                litryn_publishing_command_named(graph, in_library, name.bytes, &entry, &use);
        if (found)
        {
            c->use = &view.uses[use];
            c->use_index = use;
            c->qualified = !in_library;
        }
    }
    else if (s == LITRYN_OK)
    {
        const size_t at = litryn_command_manifest_find(
            c->declared, (litryn_command_bytes){(const unsigned char *)name.bytes, name.length});
        found = at != SIZE_MAX &&
                litryn_command_manifest_entry_at(c->declared, at, &entry) == LITRYN_OK;
    }
    litryn_spelling_destroy(&name);
    if (s == LITRYN_OK && found && c->stops)
    {
        litryn_spelling_cut(&c->command, 0);
        s = c->use ? litryn_spelling_add(&c->command, c->use->library) : s;
        s = s == LITRYN_OK && c->use ? litryn_spelling_add(&c->command, ".") : s;
        s = s == LITRYN_OK ? litryn_spelling_append(&c->command, entry.id.data, entry.id.length)
                           : s;
    }
    if (found)
    {
        *out = (called_command){.found = entry.has_body,
                                .value = !entry.has_body,
                                .returns = entry.returns,
                                .takes = entry.takes};
    }
    return s;
}

/* A refusal at `call`, of the bytes `at`: where that is one to no command, whose stand-in cannot
 * stand where it is written (a figure's picture is no text), the problem is that no command has its
 * name, built in or declared, which it names. Read from the call alone: a walk may refuse what
 * holds one it has not met. */
static litryn_result unknown_refused(coordinator *c, litryn_authored_handle call,
                                     litryn_authored_origin at)
{
    bool asked = false;
    called_command called = {0};
    litryn_result s = litryn_content_is_call(&c->request->document, c->allocator, call, &asked);
    s = s == LITRYN_OK && asked ? route_call(c, call, &called) : s;
    if (s != LITRYN_OK || !asked || called.found || called.value)
    {
        return s;
    }
    /* The problem's text, then the name in parentheses, whole. */
    litryn_spelling text;
    litryn_spelling_init(&text, c->allocator);
    litryn_authored_origin first;
    size_t segments = 0;
    s = litryn_spelling_add(&text,
                            litryn_publishing_hint_message(LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN));
    s = s == LITRYN_OK ? litryn_spelling_add(&text, " (") : s;
    const size_t name = text.length;
    s = s == LITRYN_OK ? call_name(c, call, &text, &segments, &first) : s;
    if (s == LITRYN_OK &&
        !litryn_command_find((const unsigned char *)text.bytes + name, text.length - name))
    {
        located(c, at, LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN);
        s = litryn_spelling_add(&text, ")");
        s = s == LITRYN_OK ? said_held(c, text.bytes, text.length) : s;
    }
    litryn_spelling_destroy(&text);
    return s;
}

/* Why the command cannot stand where it is called, NULL where it can: its kind decides, before any
 * Lua (LANGUAGE §9). */
static litryn_result misplaced(coordinator *c, const called_command *called, const char **why)
{
    *why = NULL;
    if (called->value)
    {
        *why = "This is a value: command; it stands in an option value, as in width: \\name(2)";
        return LITRYN_OK;
    }
    /* A visual stands among visuals or in text, where the publication graph draws it: a call met
     * here is one no graph drew (content evaluated without one). */
    if (called->returns == LITRYN_COMMAND_RETURNS_VALUE)
    {
        *why = "This command returns a value: it stands in an option value, as in width: "
               "\\name(2)";
        return LITRYN_OK;
    }
    if (called->returns == LITRYN_COMMAND_RETURNS_VISUAL)
    {
        *why = "This command returns a visual: it is drawn by the publication, in a page, group "
               "or artwork, in text or as a figure's picture";
        return LITRYN_OK;
    }
    litryn_result s = LITRYN_OK;
    bool fits = true;
    if (called->returns == LITRYN_COMMAND_RETURNS_BLOCKS)
    {
        s = stands_alone(c, &fits);
        *why = fits ? NULL
                    : "This command returns blocks: it stands on its own lines, not inside a "
                      "paragraph";
    }
    if (s == LITRYN_OK && !*why && called->takes == LITRYN_COMMAND_TAKES_INLINE)
    {
        s = inline_body(c, &fits);
        *why = fits ? NULL
                    : "This command takes inline text: its body is one paragraph, with no blank "
                      "line";
    }
    return s;
}

/* The call the assembly asks for answered: a problem, a call to no command or where its command
 * cannot stand among them, by its bytes, and one a walk for what the text shows found is not to be
 * run; one of a command by what that makes, or, untrusted, as needing trust. A walk runs none where
 * the document's calls have a total between them (litryn_document_totals_unlimited). */
static litryn_result answer_call(coordinator *c, bool *answered)
{
    const litryn_document_request *r = c->request;
    c->report.invocation = c->report.assembly.subject;
    c->report.call = c->report.assembly.call;
    *answered = true;
    if (c->report.assembly.problem)
    {
        return problem_stand_in(c, false, NULL);
    }
    called_command called;
    litryn_authored_construct_info call;
    const char *why = NULL;
    litryn_result s = route_call(c, c->report.invocation, &called);
    if (s == LITRYN_OK && !called.found && !called.value)
    {
        return problem_stand_in(c, true, NULL);
    }
    s = s == LITRYN_OK
            ? litryn_authored_result_construct(r->document.authored, c->report.invocation, &call)
            : s;
    /* What the graph left out it lists: a visual command's call it could not draw. A walk for what
     * the text shows runs its commands' all the same: what the graph read of theirs is of an
     * earlier one. */
    const bool left_out =
        !c->showing &&
        litryn_publishing_omits(r->document.publishing, r->document.authored, c->report.invocation);
    if (s == LITRYN_OK && (!call.closes || left_out))
    {
        return problem_stand_in(c, false, NULL);
    }
    s = s == LITRYN_OK ? misplaced(c, &called, &why) : s;
    if (s == LITRYN_OK && why)
    {
        return call_in_error(c, LITRYN_PUBLISHING_HINT_MISPLACED, NULL, why);
    }
    *answered = !c->walking || r->untrusted || c->unlimited;
    if (s != LITRYN_OK || !*answered)
    {
        return s;
    }
    c->returns = called.returns;
    if (r->untrusted)
    {
        return stand_in(c);
    }
    const bool stopped = command_stopped(c);
    const char *const words = stopped ? NULL : limit_met(c);
    return stopped || words ? call_stopped(c, words) : evaluate_call(c);
}

/* This document's commands as it declares them, asked for when first needed: those its graph read,
 * else read here; none where it declares them wrongly, which `out` says. */
static litryn_result declared_commands(coordinator *c, litryn_command_manifest_report *out)
{
    const litryn_document_request *r = c->request;
    *out = (litryn_command_manifest_report){.outcome = LITRYN_COMMAND_MANIFEST_VALID};
    if (!c->declared && r->document.publishing)
    {
        c->declared = litryn_publishing_commands(r->document.publishing, 0);
    }
    if (c->declared)
    {
        return LITRYN_OK;
    }
    const litryn_result s = litryn_command_manifest_collect(
        c->allocator, r->document.source, r->document.source_id, r->document.authored, NULL, out);
    c->collected = s == LITRYN_OK ? out->result : NULL;
    c->declared = c->collected;
    return s;
}

/* What the document's calls run with: its commands as it declares them and, trusted, its helpers
 * (`c->report.setup`). Helpers are optional: a document whose commands need none has no root
 * \\lua, and one whose commands are all value: functions runs no Lua at all. */
static litryn_result prepare_calls(coordinator *c)
{
    litryn_command_manifest_report declared;
    const litryn_result s = declared_commands(c, &declared);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (declared.outcome != LITRYN_COMMAND_MANIFEST_VALID)
    {
        manifest_refusal(c, declared.outcome, declared.origin);
        return LITRYN_OK;
    }
    return !c->request->untrusted && (litryn_authored_handle_is_valid(c->report.setup) ||
                                      litryn_command_manifest_has_lua(c->declared))
               ? prepare_document(c)
               : LITRYN_OK;
}

/* An occurrence of the walk, and what is round what stands in it: how many lists, the innermost
 * item, the innermost figure or table, and the occurrence itself where it is a generated list. */
typedef struct shown_place
{
    size_t occurrence;
    unsigned lists;
    litryn_semantic_holder item, figure;
    litryn_content_handle list;
} shown_place;

/* A part of a text walked for what it shows. */
typedef struct shown_item
{
    litryn_semantic_showing *showing;
    litryn_content_handle picture; /* The last generated figure's, which is no text's. */
    litryn_vector places;          /* shown_place: those the walk stands in, outermost first. */
    shown_place outside;           /* What is round the part's unit. */
} shown_item;

/* Nothing at all, or what is written elsewhere: `node`, null for nothing. */
static litryn_semantic_holder held_in(litryn_authored_handle node)
{
    return (litryn_semantic_holder){
        .at = SIZE_MAX, .element = litryn_semantic_element(node, litryn_semantic_unmade())};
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
    if (node.kind == LITRYN_CONTENT_SPACE || node.kind == LITRYN_CONTENT_TAB ||
        node.kind == LITRYN_CONTENT_NEWLINE)
    {
        litryn_content_setting kind;
        return litryn_semantic_title_space(
            title, litryn_content_setting_find(value, handle, "kind", &kind)
                       ? litryn_space_kind_scalar(kind.text, kind.text_length)
                       : ' ');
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

/* The text of setting `name` of a generated node, held; "" without one. */
static litryn_result shown_setting(const shown_item *x, const litryn_content_value *v,
                                   litryn_content_handle node, const char *name, const char **out)
{
    litryn_content_setting found;
    *out = "";
    return litryn_content_setting_find(v, node, name, &found)
               ? litryn_semantic_show_hold(x->showing, found.text, found.text_length, out)
               : LITRYN_OK;
}

/* A visual Lua made, which the graph draws (LANGUAGE §5, §9): in text, or as the picture of the
 * figure just entered. */
static litryn_result show_visual(const shown_item *x, const litryn_content_value *v,
                                 litryn_content_handle visual, litryn_authored_origin call)
{
    litryn_content_handle text;
    const unsigned char *bytes = NULL;
    const char *spelling = "";
    size_t length = 0;
    litryn_result s = litryn_content_child(v, visual, 0, &text);
    s = s == LITRYN_OK ? litryn_content_bytes(v, text, &bytes, &length) : s;
    s = s == LITRYN_OK ? litryn_semantic_show_hold(x->showing, bytes, length, &spelling) : s;
    const litryn_semantic_drawing drawing = {.spelling = (const unsigned char *)spelling,
                                             .length = length,
                                             .in_item = call,
                                             .in_text = x->picture.owner != visual.owner ||
                                                        x->picture.index != visual.index};
    return s == LITRYN_OK ? litryn_semantic_show_drawing(x->showing, &drawing) : s;
}

static litryn_result show_reference(const shown_item *x, const litryn_content_value *v,
                                    litryn_content_handle node, bool link,
                                    litryn_authored_origin call)
{
    litryn_semantic_reference r = {.item = litryn_authored_handle_null(),
                                   .node = litryn_authored_handle_null(),
                                   .in_item = call,
                                   .target_in_item = call,
                                   .generated = true,
                                   .link = link,
                                   .label = ""};
    /* A link's `to` is an id, or an address when it is a String. */
    litryn_content_setting found;
    r.url = !litryn_content_setting_find(v, node, "target", &found) ||
            found.kind == LITRYN_CONTENT_SETTING_STRING;
    const litryn_result s = r.url ? LITRYN_OK : shown_setting(x, v, node, "target", &r.label);
    /* A generated `\\ref` reads what a written one does: its target's number for a label,
     * number or label-title, its title for a title or label-title (LANGUAGE §8 "\\ref"). */
    if (!link)
    {
        const bool shown = litryn_content_setting_find(v, node, "show", &found);
        const bool both =
            shown && found.text_length == 11 && !memcmp(found.text, "label-title", 11);
        r.numbered = !shown || both ||
                     (found.text_length == 5 && !memcmp(found.text, "label", 5)) ||
                     (found.text_length == 6 && !memcmp(found.text, "number", 6));
        r.titled = both || (shown && found.text_length == 5 && !memcmp(found.text, "title", 5));
    }
    return s == LITRYN_OK ? litryn_semantic_show_reference(x->showing, &r) : s;
}

/* The picture of figure `node`, or a null handle for one without. */
static litryn_result figure_picture(const litryn_content_value *v, litryn_content_handle figure,
                                    size_t child_count, bool *found, litryn_content_handle *out)
{
    litryn_result s = LITRYN_OK;
    *found = false;
    for (size_t i = 0; s == LITRYN_OK && i < child_count; ++i)
    {
        litryn_content_handle child;
        litryn_content_node part = {0};
        s = litryn_content_child(v, figure, i, &child);
        s = s == LITRYN_OK ? litryn_content_inspect(v, child, &part) : s;
        if (s == LITRYN_OK && part.kind == LITRYN_CONTENT_VISUAL)
        {
            *found = true;
            *out = child;
        }
    }
    return s;
}

/* A generated element's title: a table's is its caption's (LANGUAGE §8), and an equation, a note
 * and a caption have none. */
static litryn_result made_title(coordinator *c, const shown_item *x, const litryn_content_value *v,
                                litryn_content_handle element, const litryn_content_node *node,
                                litryn_semantic_entry *entry)
{
    litryn_vector title;
    litryn_result s = litryn_vector_init(&title, c->allocator, 1, 1);
    for (size_t i = 0;
         node->kind == LITRYN_CONTENT_TABLE && s == LITRYN_OK && i < node->child_count; ++i)
    {
        litryn_content_handle child;
        litryn_content_node caption = {0};
        s = litryn_content_child(v, element, i, &child);
        s = s == LITRYN_OK ? litryn_content_inspect(v, child, &caption) : s;
        if (s == LITRYN_OK && caption.kind == LITRYN_CONTENT_CAPTION)
        {
            s = native_title(c, v, child, 0, &title, &entry->text_in_item);
        }
    }
    if (s == LITRYN_OK &&
        (node->kind == LITRYN_CONTENT_HEADING || node->kind == LITRYN_CONTENT_FIGURE))
    {
        s = native_title(c, v, element, 0, &title, &entry->text_in_item);
    }
    litryn_semantic_title_trim(&title);
    s = s == LITRYN_OK
            ? litryn_semantic_show_hold(x->showing, title.data, title.length, &entry->title)
            : s;
    litryn_vector_destroy(&title);
    return s;
}

/* A generated element's own `numbering:` and `start:`, a list's for its items; the index numbers
 * it (LANGUAGE §8). */
static litryn_result made_numbering(const shown_item *x, const litryn_content_value *v,
                                    litryn_content_handle element, litryn_semantic_entry *entry)
{
    litryn_content_setting found;
    if (litryn_content_setting_find(v, element, "numbering", &found) &&
        !litryn_semantic_numbering_read((const char *)found.text, found.text_length,
                                        found.kind == LITRYN_CONTENT_SETTING_STRING,
                                        &entry->numbering))
    {
        entry->numbering = (litryn_semantic_numbering){0};
    }
    if (litryn_content_setting_find(v, element, "start", &found) &&
        found.quantity.kind == LITRYN_QUANTITY_SCALAR && !found.quantity.as.scalar.negative &&
        found.quantity.as.scalar.denominator == 1 && found.quantity.as.scalar.numerator >= 1 &&
        found.quantity.as.scalar.numerator <= UINT_MAX)
    {
        entry->start = (unsigned)found.quantity.as.scalar.numerator;
    }
    /* A format is held whole, however long. */
    return litryn_semantic_show_hold(x->showing, entry->numbering.format, entry->numbering.length,
                                     &entry->numbering.format);
}

/* A generated element's entry, which stands in `holder`; it is `*in` for what stands in it. */
static litryn_result show_entry(const shown_item *x, const litryn_semantic_entry *entry,
                                litryn_semantic_holder holder, litryn_semantic_holder *in)
{
    const size_t place = litryn_semantic_shown_entries(x->showing);
    const litryn_result s = litryn_semantic_show_entry(x->showing, entry, holder);
    in->at = litryn_semantic_shown_entries(x->showing) > place ? place : SIZE_MAX;
    in->element = 0;
    return s;
}

/* Item `edge` of the generated list it stands in, whose place `at` is a copy of: counted and
 * numbered as a written one. */
static litryn_result show_list_item(shown_item *x, const litryn_content_value *v,
                                    litryn_content_handle item, size_t edge,
                                    litryn_semantic_entry *entry, shown_place *at)
{
    litryn_content_setting kind;
    entry->kind = LITRYN_SEMANTIC_ITEM;
    entry->level = at->lists;
    entry->numbered = litryn_content_setting_find(v, at->list, "kind", &kind) &&
                      kind.text_length == 8 && !memcmp(kind.text, "numbered", 8);
    litryn_result s = made_numbering(x, v, at->list, entry);
    const unsigned first = entry->start ? entry->start : 1;
    const litryn_semantic_list list = {
        .numbered = entry->numbered, .numbering = entry->numbering, .style = entry->style};
    unsigned value = edge < UINT_MAX - first ? first + (unsigned)edge : UINT_MAX;
    litryn_semantic_list_item(&list, &value, entry);
    entry->start = 0;
    s = s == LITRYN_OK ? shown_setting(x, v, item, "id", &entry->label) : s;
    return s == LITRYN_OK ? show_entry(x, entry, at->item, &at->item) : s;
}

/* A generated element that has an entry, named as event `e` says, `at` its place; any other shows
 * nothing of its own. */
static litryn_result show_element(coordinator *c, shown_item *x, const litryn_content_value *v,
                                  const litryn_assembly_event *e, const litryn_content_node *node,
                                  litryn_authored_origin call, shown_place *at)
{
    const litryn_content_handle element = e->native;
    litryn_semantic_entry entry = {.node = litryn_authored_handle_null(),
                                   .item = litryn_authored_handle_null(),
                                   .in_item = call,
                                   .label = "",
                                   .style = "",
                                   .figure_kind = "",
                                   .title = "",
                                   .parent = SIZE_MAX,
                                   .generated = true,
                                   .made = e->made};
    bool picture = false;
    /* What is round an element is so only of an item, a caption and an \\endnotes, and only an
     * item, a figure and a table are round others. */
    litryn_semantic_holder holder = held_in(litryn_authored_handle_null());
    litryn_semantic_holder none = holder;
    litryn_semantic_holder *in = &none;
    litryn_result s = LITRYN_OK;
    switch (node->kind)
    {
        case LITRYN_CONTENT_HEADING:
            entry.kind = LITRYN_SEMANTIC_HEADING;
            entry.level = node->heading_level;
            break;
        case LITRYN_CONTENT_FIGURE:
            entry.kind = LITRYN_SEMANTIC_FIGURE;
            in = &at->figure;
            s = figure_picture(v, element, node->child_count, &picture, &x->picture);
            entry.pictureless = !picture;
            break;
        case LITRYN_CONTENT_TABLE:
            entry.kind = LITRYN_SEMANTIC_TABLE;
            in = &at->figure;
            break;
        case LITRYN_CONTENT_CAPTION:
            entry.kind = LITRYN_SEMANTIC_CAPTION;
            holder = at->figure;
            break;
        case LITRYN_CONTENT_EQUATION:
            /* It counts among the authored ones, in logical order. */
            entry.kind = LITRYN_SEMANTIC_EQUATION;
            break;
        case LITRYN_CONTENT_FOOTNOTE:
        case LITRYN_CONTENT_ENDNOTE:
            entry.kind = LITRYN_SEMANTIC_NOTE;
            entry.level = node->kind == LITRYN_CONTENT_FOOTNOTE ? 1 : 2;
            break;
        case LITRYN_CONTENT_ENDNOTES:
            entry.kind = LITRYN_SEMANTIC_ENDNOTES;
            return show_entry(x, &entry, at->item, in);
        case LITRYN_CONTENT_LIST:
            ++at->lists;
            at->list = element;
            return LITRYN_OK;
        case LITRYN_CONTENT_ITEM:
            return show_list_item(x, v, element, e->edge, &entry, at);
        default:
            return LITRYN_OK;
    }
    const bool heading = node->kind == LITRYN_CONTENT_HEADING;
    const bool figure = node->kind == LITRYN_CONTENT_FIGURE;
    /* Generated headings, tables and figures are listed, as in source. */
    entry.listed = litryn_semantic_kind_listed(entry.kind);
    s = s == LITRYN_OK ? made_numbering(x, v, element, &entry) : s;
    s = s == LITRYN_OK ? shown_setting(x, v, element, "id", &entry.label) : s;
    if (!heading && node->kind != LITRYN_CONTENT_CAPTION)
    {
        /* For its `for: \\table`, `for: \\equation` or `for: \\figure` counter. */
        s = s == LITRYN_OK ? shown_setting(x, v, element, "style", &entry.style) : s;
    }
    if (figure)
    {
        /* Its kind counts apart (LANGUAGE §8); `figure` is the default kind written out. */
        s = s == LITRYN_OK ? shown_setting(x, v, element, "kind", &entry.figure_kind) : s;
        entry.figure_kind = strcmp(entry.figure_kind, "figure") ? entry.figure_kind : "";
    }
    s = s == LITRYN_OK ? made_title(c, x, v, element, node, &entry) : s;
    return s == LITRYN_OK ? show_entry(x, &entry, holder, in) : s;
}

/* What a call made, met in an item's walk at `at`. */
static litryn_result show_made(coordinator *c, shown_item *x, const litryn_assembly_event *e,
                               shown_place *at)
{
    litryn_assembly_call value;
    litryn_assembly_call calling;
    litryn_content_node node;
    litryn_result s = litryn_content_assembly_call(c->assembly, e->value, &value);
    s = s == LITRYN_OK ? litryn_content_assembly_call(c->assembly, e->call, &calling) : s;
    s = s == LITRYN_OK ? litryn_content_inspect(value.value, e->native, &node) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (node.kind == LITRYN_CONTENT_VISUAL)
    {
        return show_visual(x, value.value, e->native, calling.whole);
    }
    return node.kind == LITRYN_CONTENT_REF || node.kind == LITRYN_CONTENT_LINK
               ? show_reference(x, value.value, e->native, node.kind == LITRYN_CONTENT_LINK,
                                calling.whole)
               : show_element(c, x, value.value, e, &node, calling.whole, at);
}

/* A node of the source, met at `at`: shown, or `again`, of an earlier part, and round this one. */
static litryn_result show_written(coordinator *c, shown_item *x, const litryn_assembly_event *e,
                                  shown_place *at)
{
    const litryn_authored_result *authored = c->request->document.authored;
    litryn_authored_node_info info;
    litryn_authored_construct_info construct = {.core_form = LITRYN_AUTHORED_CORE_NONE};
    const size_t place = litryn_semantic_shown_entries(x->showing);
    litryn_result s =
        e->again ? LITRYN_OK : litryn_semantic_show_node(x->showing, e->node, e->made);
    s = s == LITRYN_OK ? litryn_authored_result_node(authored, e->node, &info) : s;
    if (s == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        s = litryn_authored_result_construct(authored, e->node, &construct);
    }
    const bool shown = litryn_semantic_shown_entries(x->showing) > place;
    const litryn_semantic_holder here =
        e->again ? held_in(e->node) : (litryn_semantic_holder){.at = shown ? place : SIZE_MAX};
    litryn_semantic_holder in = at->item;
    bool held = false;
    switch (construct.core_form)
    {
        case LITRYN_AUTHORED_CORE_LIST:
            ++at->lists;
            break;
        case LITRYN_AUTHORED_CORE_ITEM:
        case LITRYN_AUTHORED_CORE_ENDNOTES:
            held = true;
            break;
        case LITRYN_AUTHORED_CORE_FIGURE:
        case LITRYN_AUTHORED_CORE_TABLE:
            at->figure = here;
            break;
        case LITRYN_AUTHORED_CORE_CAPTION:
            in = at->figure;
            held = true;
            break;
        default:
            break;
    }
    if (held && shown)
    {
        litryn_semantic_show_held(x->showing, place, in, at->lists);
    }
    at->item = construct.core_form == LITRYN_AUTHORED_CORE_ITEM ? here : at->item;
    return s;
}

/* The walk's events are the order output has: an input a callback omitted is absent, and one it
 * moved counts where it landed. */
static litryn_result show_event(coordinator *c, shown_item *x, const litryn_assembly_event *e)
{
    if (e->kind != LITRYN_ASSEMBLY_ENTER)
    {
        return LITRYN_OK;
    }
    const shown_place *places = x->places.data;
    while (x->places.length && places[x->places.length - 1].occurrence != e->parent)
    {
        --x->places.length;
    }
    /* Nothing round a note's mark is round its body. */
    const litryn_semantic_holder none = held_in(litryn_authored_handle_null());
    shown_place at = x->places.length ? places[x->places.length - 1]
                     : e->collected   ? (shown_place){.item = none, .figure = none}
                                      : x->outside;
    at.occurrence = e->occurrence;
    const litryn_result s = e->collected   ? litryn_semantic_show_body(x->showing, e->node, e->made)
                            : !e->authored ? show_made(c, x, e, &at)
                            : !e->invocation ? show_written(c, x, e, &at)
                                             : LITRYN_OK;
    return s == LITRYN_OK ? litryn_vector_append(&x->places, &at, 1) : s;
}

/* The part walked by itself, each call in it answered as the text's evaluation answers it. */
static litryn_result walk_item(coordinator *c, shown_item *x)
{
    bool more = true;
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && c->report.outcome == LITRYN_DOCUMENT_EVALUATED &&
           (more || c->report.assembly.outcome != LITRYN_ASSEMBLY_COMPLETE))
    {
        litryn_assembly_event e;
        s = litryn_content_assembly_step(c->assembly, &e, &more);
        if (s != LITRYN_OK || more)
        {
            s = s == LITRYN_OK ? show_event(c, x, &e) : s;
            continue;
        }
        s = litryn_content_assembly_report(c->assembly, &c->report.assembly);
        if (s == LITRYN_OK && c->report.assembly.outcome == LITRYN_ASSEMBLY_NEEDS_CALL)
        {
            bool answered;
            s = c->report.assembly.problem
                    ? litryn_semantic_show_error(x->showing, c->report.assembly.subject)
                    : LITRYN_OK;
            s = s == LITRYN_OK ? answer_call(c, &answered) : s;
        }
        else if (s == LITRYN_OK && c->report.assembly.outcome != LITRYN_ASSEMBLY_COMPLETE)
        {
            c->report.outcome = LITRYN_DOCUMENT_ASSEMBLY;
        }
    }
    return s;
}

/* A walk over, and the stand-ins its calls were answered with. */
static void walk_end(coordinator *c)
{
    litryn_content_assembly_destroy(c->assembly);
    c->assembly = NULL;
    c->refusing = NULL;
    for (size_t i = 0; i < c->stand_ins.length; ++i)
    {
        litryn_content_destroy(((litryn_content_value **)c->stand_ins.data)[i]);
    }
    c->stand_ins.length = 0;
}

/* What the calls that ran made. */
static void results_drop(litryn_vector *calls)
{
    for (size_t i = 0; i < calls->length; ++i)
    {
        litryn_luajit_destroy(((litryn_luajit_result **)calls->data)[i]);
    }
    calls->length = 0;
}

/* `*part`, the facts of a part as written, held, made what it shows (semantic_showing.h), held in
 * their place by whoever outlives the evaluation. The report says a refusal. */
static litryn_result show_part(coordinator *c, const litryn_semantic_facts **part)
{
    const litryn_document_request *r = c->request;
    const litryn_semantic_stretch *of = &(*part)->of;
    const litryn_assembly_part alone = {
        .node = of->unit.item, .after = of->after, .upto = of->inner};
    litryn_assembly_work *spent = &c->result->work.assembly;
    litryn_assembly_request q = {.document = r->document,
                                 .revision = r->revision,
                                 .source_length = r->source_length,
                                 .identity = r->identity,
                                 .calls = r->limits.calls - spent->calls,
                                 .alone = &alone};
    if (!flow_remaining(c, &q.limits) || (!q.calls && !limit(c, LITRYN_DOCUMENT_LIMIT_FLOW)))
    {
        return LITRYN_OK;
    }
    const litryn_semantic_standing *in = &of->unit.at;
    shown_item x = {
        .outside = {.lists = in->lists, .item = held_in(in->item), .figure = held_in(in->figure)}};
    const litryn_semantic_facts *facts = NULL;
    litryn_result s =
        litryn_vector_init(&x.places, c->allocator, sizeof(shown_place), _Alignof(shown_place));
    s = s == LITRYN_OK ? litryn_semantic_showing_create(c->result->allocator, r->document.authored,
                                                        *part, &x.showing)
                       : s;
    c->showing = x.showing;
    s = s == LITRYN_OK ? litryn_content_assembly_create(c->allocator, &q, &c->assembly) : s;
    s = s == LITRYN_OK ? walk_item(c, &x) : s;
    s = s == LITRYN_OK && c->report.outcome == LITRYN_DOCUMENT_EVALUATED
            ? litryn_semantic_showing_finish(x.showing, &facts)
            : s;
    if (facts)
    {
        const litryn_assembly_work *w = &c->report.assembly.work;
        spent->calls += w->calls;
        spent->flow.visits += w->flow.visits;
        spent->flow.bytes += w->flow.bytes;
        spent->flow.records += w->flow.records;
        spent->flow.logical += w->flow.logical;
        spent->flow.persistent_empty += w->flow.persistent_empty;
        litryn_semantic_facts_drop(*part);
        *part = facts;
    }
    litryn_semantic_showing_destroy(x.showing);
    litryn_vector_destroy(&x.places);
    walk_end(c);
    results_drop(&c->result->calls);
    return s;
}

/* What refusing a call said, taken back. */
static void unsaid(coordinator *c)
{
    c->report.outcome = LITRYN_DOCUMENT_EVALUATED;
    c->report.limit = LITRYN_DOCUMENT_LIMIT_NONE;
    c->report.manifest = LITRYN_COMMAND_MANIFEST_VALID;
    c->report.origin = (litryn_authored_origin){0};
    c->report.has_origin = false;
    c->report.hint = LITRYN_PUBLISHING_HINT_NONE;
    c->report.runtime = (litryn_luajit_view){0};
    litryn_document_report_release(&c->report);
}

/* A call a walk of the story's last realization asks for (litryn_content_drive_request.answer),
 * answered as a whole evaluation answers it. What that would refuse is none the walk is answered:
 * it is then met again there, and reported. */
static litryn_result answer_walk(void *user, litryn_content_assembly *walk, bool *answered)
{
    coordinator *c = user;
    litryn_command_manifest_report declared;
    *answered = false;
    litryn_result s = declared_commands(c, &declared);
    if (s != LITRYN_OK || declared.outcome != LITRYN_COMMAND_MANIFEST_VALID)
    {
        return s;
    }
    const litryn_assembly_report none = c->report.assembly;
    c->assembly = walk;
    c->walking = true;
    s = litryn_content_assembly_report(walk, &c->report.assembly);
    s = s == LITRYN_OK ? answer_call(c, answered) : s;
    *answered = *answered && c->report.outcome == LITRYN_DOCUMENT_EVALUATED;
    unsaid(c);
    c->report.assembly = none;
    c->report.invocation = litryn_authored_handle_null();
    c->report.call = SIZE_MAX;
    c->assembly = NULL;
    c->walking = false;
    return s;
}

static litryn_result mend(evaluation_rounds *x, const litryn_document_report *out, bool *mended);

/* What the story's text is refused for (litryn_content_refused_fn): located, and where something
 * stands in for it, taken back. */
static litryn_result refused_text(void *user, const litryn_content_assembly *walk,
                                  const litryn_content_realize_report *refusal, bool *mended)
{
    coordinator *c = user;
    c->report.outcome = LITRYN_DOCUMENT_REALIZATION;
    c->report.realization = *refusal;
    c->refusing = walk;
    litryn_result s = misplaced_lua(c);
    s = s == LITRYN_OK ? mend(c->rounds, &c->report, mended) : s;
    if (s == LITRYN_OK && *mended)
    {
        unsaid(c);
    }
    c->refusing = c->assembly;
    return s;
}

/* How many calls of a text ran Lua where its evaluation was trusted: all but the problems. */
static size_t ran_count(const litryn_text_sequence *text)
{
    return litryn_text_sequence_called(text, LITRYN_TEXT_CALLS) -
           litryn_text_sequence_called(text, LITRYN_TEXT_PROBLEMS);
}

/* A stated change of the story's text (litryn_story_change): its realization made by the driver
 * from the one its last view holds (litryn_content_realize_driven), only the calls its walks meet
 * run. Nothing before realization reads the text of a story whose realization declares its chunks:
 * the statement, the last view, the numbers its chunks read and those calls decide alone. What else
 * a chunk or a call reads (a picture's natural size, an option's value, a command and its Lua)
 * comes from declarations of the root, which the statement holds as they were, and from the files
 * and the Lua the two graphs were made from: a view of others is not taken. A text whose calls run
 * is evaluated whole where they have a total between them, as answer_call says. *decided too where
 * its walks refused what stands in the text, which the report's outcome says. */
static litryn_result take_last(coordinator *c, bool *decided)
{
    const litryn_document_request *r = c->request;
    const litryn_story_change *e = &r->change;
    const litryn_authored_handle text = c->report.identity.story_content;
    const litryn_publishing_outside *outside = &c->report.identity.outside;
    litryn_evaluated_snapshot view;
    litryn_result s = litryn_evaluated_get(r->last, &view);
    if (s != LITRYN_OK || view.outside.files != outside->files ||
        view.outside.lua_stands_in != outside->lua_stands_in ||
        !litryn_authored_handle_is_valid(text))
    {
        return s;
    }
    litryn_content_realized last;
    s = litryn_evaluated_realized(r->last, &last);
    if (s != LITRYN_OK || (!r->untrusted && !c->unlimited && ran_count(last.records.chunks)))
    {
        return s;
    }
    litryn_content_drive_request q = {
        .last = &last,
        .source = r->document.source,
        .authored = r->document.authored,
        .semantics = r->document.semantics ? r->document.semantics
                                           : litryn_publishing_semantics(r->document.publishing),
        .text = text,
        .document = &r->document,
        .baseline = r->baseline,
        .composition = &c->result->composition,
        .amounts = &c->result->protrusion,
        .revision = r->revision,
        .identity = r->identity,
        .source_length = r->source_length,
        .calls = r->limits.calls,
        .touched = e->touched,
        .touched_count = e->touched_count,
        .renewed = e->renewed,
        .renewed_count = e->renewed_count,
        .reuse = r->text,
        .answer = answer_walk,
        .refused = refused_text,
        .user = c};
    if (!flow_remaining(c, &q.limits))
    {
        return LITRYN_OK;
    }
    /* The numbers read again: those that changed since the last view read them, when the numbers
     * it read are held. */
    litryn_semantic_changes changes;
    s = litryn_semantic_changes_init(&changes, c->allocator);
    if (s == LITRYN_OK && e->numbered && r->document.semantic_last)
    {
        s = litryn_semantic_changes_state(&changes, q.semantics, r->document.semantic_last,
                                          r->document.semantic_revision);
        q.changes = s == LITRYN_OK && changes.stated ? &changes : NULL;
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
    }
    const bool refused = c->report.local == LITRYN_CONTENT_DRIVE_REFUSED;
    c->report.outcome = refused ? LITRYN_DOCUMENT_REALIZATION : c->report.outcome;
    *decided = made || refused;
    if (!*decided)
    {
        walk_end(c);
        results_drop(&c->result->calls);
    }
    return s;
}

/* What a call's arguments name is read in the document, for each sits there, a library's command's
 * too. */
static void bind_names(coordinator *c)
{
    const litryn_content_document_context *d = &c->request->document;
    if (d->publishing)
    {
        c->names = litryn_publishing_names_init(&c->scope, d->publishing, d->source, d->source_id,
                                                d->authored);
        c->values = (litryn_command_values){.user = c, .read = read_argument};
    }
}

/* What the text starts from: the document's own declarations and the text's, its context and its
 * composition. */
static litryn_result read_context(coordinator *c)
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
    if (r->document.publishing)
    {
        litryn_composition_spec *const spec = &c->report.composition.spec;
        litryn_publishing_view model;
        s = litryn_publishing_get(r->document.publishing, &model);
        if (s != LITRYN_OK)
        {
            return s;
        }
        spec->left_page = (spec->placement == LITRYN_COMPOSITION_PLACE_OUTSIDE ||
                           spec->placement == LITRYN_COMPOSITION_PLACE_INSIDE) &&
                          litryn_publishing_alignment_side(&model, r->document.story) ==
                              LITRYN_PUBLISHING_SIDE_LEFT;
    }
    c->result->composition = c->report.composition.spec;
    return litryn_composition_amounts_intern(c->allocator, &c->report.composition,
                                             &c->result->work.context.flow, &c->result->protrusion);
}

/* The same, each option in error there left out as it is found: nothing has read it yet. */
static litryn_result settle_context(coordinator *c)
{
    litryn_result s = LITRYN_OK;
    for (bool mended = true; s == LITRYN_OK && mended;)
    {
        mended = false;
        s = read_context(c);
        if (s == LITRYN_OK && c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
        {
            s = mend(c->rounds, &c->report, &mended);
        }
        if (mended)
        {
            unsaid(c);
        }
    }
    c->rounds->changed = false;
    return s;
}

static litryn_result evaluate(coordinator *c)
{
    const litryn_document_request *r = c->request;
    litryn_result s = settle_context(c);
    if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        return s;
    }
    bind_names(c);
    if (r->last && r->change.stated && r->document.publishing && r->text.locate)
    {
        bool decided = false;
        s = take_last(c, &decided);
        if (s != LITRYN_OK || decided)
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
    c->refusing = c->assembly;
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
    s = prepare_calls(c);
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
        bool answered;
        s = answer_call(c, &answered);
        if (s != LITRYN_OK || c->report.outcome != LITRYN_DOCUMENT_EVALUATED)
        {
            return s;
        }
    }
    litryn_content_realize_request rr = {.assembly = c->assembly,
                                         .identity = r->identity,
                                         .baseline = r->baseline,
                                         .document = &r->document,
                                         .composition = &c->result->composition,
                                         .amounts = &c->result->protrusion,
                                         .text = r->text,
                                         .refused = refused_text,
                                         .user = c};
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
        c->report.outcome = LITRYN_DOCUMENT_REALIZATION; /* Told already (refused_text). */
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

/* Whether a request says all an evaluation needs. */
static litryn_result request_checked(litryn_allocator allocator, const litryn_document_request *r)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || r->document.source == NULL ||
        r->document.authored == NULL || r->limits.calls == 0 || r->limits.storage_bytes == 0 ||
        r->limits.payload_bytes == 0 || r->limits.instructions == 0 ||
        r->limits.native_operations == 0 || r->limits.table_entries == 0 ||
        r->limits.binding_visits == 0 || r->limits.binding_bytes == 0 ||
        r->limits.graph_nodes == 0 || r->limits.graph_edges == 0 || r->limits.graph_bytes == 0 ||
        r->limits.flow.visits == 0 || r->limits.flow.inspected_bytes == 0 ||
        r->limits.flow.records == 0 || r->limits.flow.persistent_empty == 0 ||
        r->limits.flow.logical_bytes == 0 || r->limits.flow.depth == 0 ||
        r->limits.flow.storage_bytes == 0 || !litryn_luajit_limits_valid(r->operation) ||
        r->binding.bytes == 0 || r->binding.visits == 0 || r->binding.depth == 0 ||
        r->binding.storage_bytes == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (r->revision != litryn_source_revision(r->document.source))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    return r->source_length == litryn_source_length(r->document.source)
               ? LITRYN_OK
               : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* An evaluation of `r`, checked, begun: its report, and a result with nothing in it yet. No result
 * where a status says why, or the report, that the request's storage does not hold one. Where there
 * is one, whatever the status, it is ended (evaluation_end). */
static litryn_result evaluation_begin(litryn_allocator allocator, const litryn_document_request *r,
                                      bool collecting, coordinator *c)
{
    *c = (coordinator){.request = r, .unlimited = litryn_document_totals_unlimited(&r->limits)};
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
        const litryn_content_document_context *d = &r->document;
        litryn_publishing_view publishing;
        /* The index reads the written items, before there need be a page
         * or a physical copy of a text. */
        litryn_result association =
            collecting ? litryn_publishing_check_source(d->publishing, d->source, d->source_id,
                                                        d->authored)
                       : litryn_publishing_bind(d->publishing, d->source, d->source_id, d->authored,
                                                d->story, &initial.identity.story_content);
        association = association == LITRYN_OK ? litryn_publishing_get(d->publishing, &publishing)
                                               : association;
        if (association != LITRYN_OK)
        {
            return association;
        }
        initial.identity.outside = publishing.outside;
        if (!collecting)
        {
            const litryn_publishing_story_view story =
                litryn_publishing_story_at(publishing.order, d->story);
            if (story.copy.text)
            {
                c->stops = true; /* Always walked whole. */
                page_number = (litryn_u32)(story.copy.page + 1);
                page_label = litryn_publishing_page_at(publishing.order, story.copy.page).label;
            }
            initial.identity.story_source = d->source;
            initial.identity.story_authored = d->authored;
            story_id = story.id;
        }
    }
    c->report = initial;
    if (r->limits.storage_bytes < sizeof(litryn_document_result))
    {
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_STORAGE);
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
    result->untrusted = r->untrusted;
    result->page_number = page_number;
    result->page_label = "";
    c->result = result;
    c->allocator = (litryn_allocator){.user = result, .allocate = allocate, .deallocate = release};
    litryn_spelling_init(&c->command, c->allocator);
    /* Its diagnostic is the caller's, past the result's life. */
    litryn_held_text_init(&c->report.text, allocator);
    s = litryn_vector_init(&result->calls, c->allocator, sizeof(litryn_luajit_result *),
                           _Alignof(litryn_luajit_result *));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->stand_ins, c->allocator, sizeof(litryn_content_value *),
                               _Alignof(litryn_content_value *));
        litryn_held_text_init(&c->labels, c->allocator);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->stopped.commands, c->allocator, sizeof(const char *),
                               _Alignof(const char *));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->stopped.were, c->allocator, sizeof(litryn_semantic_stopped),
                               _Alignof(litryn_semantic_stopped));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->stopped.told, c->allocator, sizeof(litryn_semantic_stopped),
                               _Alignof(litryn_semantic_stopped));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&result->left_out, c->allocator, sizeof(litryn_semantic_issue),
                               _Alignof(litryn_semantic_issue));
        litryn_held_text_init(&result->names, c->allocator);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_held_text_copy(&result->names, story_id, &c->report.identity.story_id);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_held_text_copy(&result->names, page_label, &result->page_label);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_protrusion_tables_init(&result->protrusion, c->allocator);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&c->bindings, c->allocator, sizeof(litryn_content_binding),
                               _Alignof(litryn_content_binding));
    }
    return s;
}

/* What the evaluation held but its result let go, and `s`, what stopped it, said by the report
 * where a limit did. */
static litryn_result evaluation_end(coordinator *c, litryn_result s)
{
    walk_end(c);
    litryn_command_manifest_destroy(c->collected);
    c->collected = NULL;
    c->declared = NULL;
    litryn_vector_destroy(&c->bindings);
    litryn_vector_destroy(&c->stand_ins);
    litryn_vector_destroy(&c->stopped.commands);
    litryn_vector_destroy(&c->stopped.were);
    litryn_vector_destroy(&c->stopped.told);
    litryn_held_text_destroy(&c->labels);
    litryn_spelling_destroy(&c->command);
    if (c->result->limited && !c->result->failed)
    {
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_STORAGE);
        s = LITRYN_OK;
    }
    else if (s == LITRYN_ERROR_LIMIT)
    {
        (void)limit(c, LITRYN_DOCUMENT_LIMIT_FLOW);
        s = LITRYN_OK;
    }
    c->report.work = c->result->work;
    return s;
}

/* The call in text holding a refusal's option or value, which stands in for it, or null. */
static litryn_result refused_call(const litryn_document_request *r,
                                  const litryn_document_report *report, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    if (report->outcome != LITRYN_DOCUMENT_REALIZATION || !report->has_origin ||
        report->hint == LITRYN_PUBLISHING_HINT_NONE)
    {
        return LITRYN_OK;
    }
    return litryn_publishing_call_in_text(r->document.authored, report->origin, out);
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
 * in with its call. Of a value read whole, a part left out before is read all the same (a colour's
 * `r:`, a family of a list): then it is the option holding that part. */
static litryn_result refused_option(const litryn_document_request *r,
                                    const litryn_document_report *report,
                                    litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    /* Where it lies decides, whatever it was refused for. */
    if (!standable(report) || !report->has_origin || !r->document.publishing ||
        report->hint == LITRYN_PUBLISHING_HINT_NONE)
    {
        return LITRYN_OK;
    }
    return litryn_publishing_option_at(r->document.publishing, r->document.authored, report->origin,
                                       out);
}

static void rounds_destroy(evaluation_rounds *x)
{
    litryn_publishing_destroy(x->reading);
    litryn_vector_destroy(&x->standing);
    litryn_vector_destroy(&x->touched);
    litryn_vector_destroy(&x->left);
}

/* Option `option` of a declaration the text reads, at the refusal `out`, left out: the graph is
 * read so from here on. What it is refused for with a part left out, by the graph or before, is
 * that part's problem, which is told already. */
static litryn_result leave_out(evaluation_rounds *x, litryn_authored_handle option,
                               const litryn_document_report *out)
{
    const litryn_semantic_issue issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                         .origin = out->origin,
                                         .label = "",
                                         .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                 (unsigned)out->hint};
    litryn_result s =
        x->reading
            ? LITRYN_OK
            : litryn_publishing_borrow(x->allocator, x->asked->document.publishing, &x->reading);
    bool told = false;
    s = s == LITRYN_OK ? litryn_publishing_hide(x->reading, option, &told) : s;
    if (s == LITRYN_OK && !told)
    {
        /* Or by syntax: something of it is not written yet. */
        s = litryn_authored_told_within(x->allocator, x->request.document.authored, option, false,
                                        &told);
    }
    s = s == LITRYN_OK && !told ? litryn_vector_append(&x->left, &issue, 1) : s;
    x->request.document.publishing = s == LITRYN_OK ? x->reading : x->asked->document.publishing;
    return s;
}

/* Where among the calls standing in `call` is, or belongs. */
static size_t standing_place(const evaluation_rounds *x, litryn_authored_handle call)
{
    const litryn_content_stand_in *all = x->stand_ins.items;
    size_t lo = 0;
    size_t hi = x->stand_ins.count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        lo = all[mid].call.index < call.index ? mid + 1 : lo;
        hi = all[mid].call.index < call.index ? hi : mid;
    }
    return lo;
}

/* Those standing in made the rounds' own, with room for one more. */
static litryn_result standing_own(evaluation_rounds *x)
{
    const bool own = x->stand_ins.items == x->standing.data;
    litryn_result s = litryn_vector_reserve(&x->standing, x->stand_ins.count + 1);
    s = s == LITRYN_OK && !own
            ? litryn_vector_append(&x->standing, x->stand_ins.items, x->stand_ins.count)
            : s;
    x->stand_ins.items = s == LITRYN_OK || own ? x->standing.data : x->stand_ins.items;
    return s;
}

static litryn_result stand(evaluation_rounds *x, const litryn_content_stand_in *in)
{
    const litryn_result s = standing_own(x);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_content_stand_in *all = x->standing.data;
    const size_t at = standing_place(x, in->call);
    memmove(all + at + 1, all + at, (x->standing.length - at) * sizeof(*all));
    all[at] = *in;
    x->stand_ins.count = ++x->standing.length;
    x->changed = true;
    return LITRYN_OK;
}

static litryn_result rounds_init(evaluation_rounds *x, litryn_allocator allocator,
                                 const litryn_document_request *r)
{
    *x = (evaluation_rounds){.allocator = allocator, .asked = r, .request = *r};
    x->stand_ins = r->document.stand_ins ? *r->document.stand_ins : x->stand_ins;
    x->request.document.stand_ins = &x->stand_ins;
    litryn_result s = litryn_vector_init(&x->standing, allocator, sizeof(litryn_content_stand_in),
                                         _Alignof(litryn_content_stand_in));
    s = s == LITRYN_OK ? litryn_vector_init(&x->touched, allocator, sizeof(litryn_edit_range),
                                            _Alignof(litryn_edit_range))
                       : s;
    s = s == LITRYN_OK ? litryn_vector_init(&x->left, allocator, sizeof(litryn_semantic_issue),
                                            _Alignof(litryn_semantic_issue))
                       : s;
    /* What layout failed at is these rounds' to widen too. */
    const litryn_content_unset *unset = r->document.unset;
    for (size_t i = 0; s == LITRYN_OK && unset && i < unset->call_count; ++i)
    {
        s = litryn_content_stand_in_of(
                &(litryn_content_document_context){.stand_ins = &x->stand_ins},
                unset->calls[i].call)
                ? LITRYN_OK
                : stand(x, &unset->calls[i]);
    }
    x->changed = false;
    return s;
}

static litryn_result stand_no_more(evaluation_rounds *x, litryn_authored_handle call)
{
    const litryn_result s = standing_own(x);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_content_stand_in *all = x->standing.data;
    const size_t at = standing_place(x, call);
    memmove(all + at, all + at + 1, (x->standing.length - at - 1) * sizeof(*all));
    x->stand_ins.count = --x->standing.length;
    x->changed = true;
    return LITRYN_OK;
}

/* The innermost call standing in that holds the refusal `out`, or null: its bytes cannot stand
 * where it is written (a figure's picture). */
static litryn_result standing_refused(const evaluation_rounds *x, const litryn_document_report *out,
                                      litryn_authored_handle *call)
{
    const litryn_content_document_context *d = &x->request.document;
    *call = litryn_authored_handle_null();
    if (!out->has_origin || !x->stand_ins.count)
    {
        return LITRYN_OK;
    }
    litryn_result s = litryn_publishing_call_in_text(d->authored, out->origin, call);
    while (s == LITRYN_OK && litryn_authored_handle_is_valid(*call) &&
           !litryn_content_stand_in_of(d, *call))
    {
        s = litryn_publishing_call_around(d->authored, *call, call);
    }
    return s;
}

/* `call`, which stands in and cannot where it is written, widened to the call in text holding it
 * (the figure), for the same problem. Where none does, or that one stands in too, nothing can: what
 * it was refused for first is what the text is. */
static litryn_result widen(evaluation_rounds *x, litryn_authored_handle call, bool *mended)
{
    const litryn_content_document_context *d = &x->request.document;
    litryn_content_stand_in in = *litryn_content_stand_in_of(d, call);
    litryn_result s = stand_no_more(x, call);
    s = s == LITRYN_OK ? litryn_publishing_call_around(d->authored, call, &in.call) : s;
    *mended = s == LITRYN_OK && litryn_authored_handle_is_valid(in.call) &&
              !litryn_content_stand_in_of(d, in.call);
    if (s == LITRYN_OK && !*mended)
    {
        x->has_never = true;
        x->never = in.issue.origin;
    }
    return *mended ? stand(x, &in) : s;
}

/* The call in text the refusal `out` lies in stands in as its bytes, for that problem. */
static litryn_result stand_in_for(evaluation_rounds *x, const litryn_document_report *out,
                                  bool *mended)
{
    const litryn_content_document_context *d = &x->request.document;
    litryn_content_stand_in in = {.issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR, .label = ""}};
    litryn_result s = refused_call(&x->request, out, &in.call);
    if (s != LITRYN_OK || !litryn_authored_handle_is_valid(in.call) ||
        (x->has_never && x->never.source_entry == out->origin.source_entry &&
         x->never.start == out->origin.start && x->never.length == out->origin.length))
    {
        return s;
    }
    /* A list nested too deep is the limit's problem (2002). */
    in.issue.code = out->realization.typography_outcome == LITRYN_TYPOGRAPHY_LIST_DEPTH
                        ? litryn_semantic_issue_code(
                              &(litryn_semantic_issue){.kind = LITRYN_SEMANTIC_LIST_DEPTH})
                        : LITRYN_PUBLISHING_HINT_PROBLEM_BASE + (unsigned)out->hint;
    in.issue.origin = out->origin;
    /* A problem the graph left out what the call holds for is the graph's, which lists it where it
     * stands (a file where it is named); so is one of a call not finished syntax's. */
    litryn_authored_origin whole;
    s = litryn_authored_result_whole(d->authored, in.call, &whole);
    s = s == LITRYN_OK
            ? litryn_authored_told_within(x->allocator, d->authored, in.call, false, &in.listed)
            : s;
    in.listed = in.listed || (s == LITRYN_OK &&
                              left_out_within(x->asked->document.publishing, whole) == out->hint);
    s = s == LITRYN_OK ? stand(x, &in) : s;
    *mended = s == LITRYN_OK;
    return s;
}

/* What stands in for the refusal `out` from here on, *mended where something does (LANGUAGE
 * "Problems and their stand-ins"): an option of a declaration the text reads (a style's value,
 * through `text-style:`, `base:` or the document's style) is left out; an option or value of a call
 * in text is that call's problem, which stands in as its bytes. A refusal nothing in text or in a
 * declaration holds is the text's, and so is one nothing can stand in for. */
static litryn_result mend(evaluation_rounds *x, const litryn_document_report *out, bool *mended)
{
    litryn_authored_handle at;
    *mended = false;
    litryn_result s = refused_option(&x->request, out, &at);
    if (s == LITRYN_OK && litryn_authored_handle_is_valid(at))
    {
        s = leave_out(x, at, out);
        x->changed = *mended = s == LITRYN_OK;
        return s;
    }
    s = s == LITRYN_OK ? standing_refused(x, out, &at) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    return litryn_authored_handle_is_valid(at) ? widen(x, at, mended)
                                               : stand_in_for(x, out, mended);
}

static int range_order(const void *left, const void *right)
{
    const litryn_edit_range *a = left;
    const litryn_edit_range *b = right;
    return a->start != b->start ? (a->start > b->start) - (a->start < b->start)
                                : (a->end < b->end) - (a->end > b->end);
}

/* The change of the story's text `text` stated for the next round: the bytes of what the rounds
 * found to stand in are among those it touched, for in its last realization something else stands
 * there, however little of that changed. They are stated where they lie from the text's beginning,
 * which what changed before the text moved. A change is stated in the document's own file: a
 * call outside the text, or in another file's, leaves none stated. */
static litryn_result restate(evaluation_rounds *x, litryn_authored_handle text)
{
    const litryn_story_change *asked = &x->asked->change;
    litryn_story_change *change = &x->request.change;
    const litryn_content_stand_in *in = x->stand_ins.items;
    const litryn_authored_result *authored = x->request.document.authored;
    litryn_content_realized last;
    litryn_authored_origin body;
    litryn_result s = litryn_evaluated_realized(x->asked->last, &last);
    s = s == LITRYN_OK ? litryn_content_text_extent(authored, text, &body) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_vector calls;
    s = litryn_vector_init(&calls, x->allocator, sizeof(litryn_edit_range),
                           _Alignof(litryn_edit_range));
    for (size_t i = 0; s == LITRYN_OK && change->stated && i < x->stand_ins.count; ++i)
    {
        if (litryn_content_stand_in_of(&x->asked->document, in[i].call))
        {
            continue;
        }
        litryn_authored_origin o = {0};
        s = litryn_authored_result_whole(authored, in[i].call, &o);
        change->stated = s == LITRYN_OK && !o.source_entry && !body.source_entry &&
                         o.start >= body.start && o.start + o.length <= body.start + body.length;
        if (change->stated)
        {
            const size_t start = last.text_start + (o.start - body.start);
            const litryn_edit_range range = {
                .start = start, .end = start + o.length, .length = o.length};
            s = litryn_vector_append(&calls, &range, 1);
        }
    }
    litryn_edit_range *all = calls.data;
    if (s == LITRYN_OK && change->stated)
    {
        if (calls.length > 1)
        {
            qsort(all, calls.length, sizeof(*all), range_order);
        }
        size_t outer = 0;
        for (size_t i = 0; i < calls.length; ++i)
        {
            if (!outer || all[i].start >= all[outer - 1].end)
            {
                all[outer++] = all[i];
            }
        }
        x->touched.length = 0;
        s = litryn_vector_append(&x->touched, asked->touched, asked->touched_count);
        s = s == LITRYN_OK ? litryn_edit_ranges_follow(&x->touched, all, outer) : s;
        change->touched = x->touched.data;
        change->touched_count = x->touched.length;
    }
    litryn_vector_destroy(&calls);
    return s;
}

/* One round. What it read of the pages is recorded only where it stands: the round after one that
 * refused reads it again. */
static litryn_result run_round(evaluation_rounds *x, litryn_document_report *out)
{
    const litryn_document_request *r = &x->request;
    litryn_vector *reads = r->document.pages ? r->document.pages->reads : NULL;
    const size_t read = reads ? reads->length : 0;
    coordinator c = {0};
    ++x->evaluations;
    x->changed = false;
    litryn_result s = evaluation_begin(x->allocator, r, false, &c);
    litryn_document_result *result = c.result;
    if (result)
    {
        c.rounds = x;
        s = s == LITRYN_OK ? evaluate(&c) : s;
        copy_failure_route(&c);
        s = evaluation_end(&c, s);
    }
    if (!result || s != LITRYN_OK || c.report.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        litryn_document_destroy(result);
        c.report.work.live_bytes = 0;
        if (reads)
        {
            reads->length = read;
        }
    }
    else
    {
        c.report.result = result;
        result->source_identity = r->document.source;
        result->identity = c.report.identity;
        result->identity.setup = c.report.setup;
    }
    if (s != LITRYN_OK)
    {
        litryn_document_report_release(&c.report);
        return s;
    }
    litryn_document_report_release(out);
    *out = c.report;
    return LITRYN_OK;
}

/* The text evaluated until nothing more is found that something stands in for. A round finds all
 * the text is refused for that does not come only of what stands in then, so their number grows
 * with how deep what is in error stands in what is, never with how much of it there is. The rounds
 * of a stated change are as long as what it touched; the third that is refused is the last of them.
 */
static litryn_result run_rounds(evaluation_rounds *x, litryn_document_report *out)
{
    enum
    {
        DRIVEN = 3
    };

    for (size_t driven = 0;;)
    {
        litryn_result s = run_round(x, out);
        if (s != LITRYN_OK || out->outcome == LITRYN_DOCUMENT_EVALUATED)
        {
            return s;
        }
        const bool walked = out->local == LITRYN_CONTENT_DRIVE_REFUSED;
        if (!x->changed && !walked)
        {
            return LITRYN_OK;
        }
        driven += walked;
        x->request.change.stated = walked && x->changed && driven < DRIVEN && !x->reading;
        s = x->request.change.stated ? restate(x, out->identity.story_content) : LITRYN_OK;
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
}

litryn_result litryn_document_evaluate(litryn_allocator allocator, const litryn_document_request *r,
                                       litryn_document_report *out)
{
    evaluation_rounds x;
    litryn_result s = out ? request_checked(allocator, r) : LITRYN_ERROR_INVALID_ARGUMENT;
    s = s == LITRYN_OK ? rounds_init(&x, allocator, r) : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_document_report report = {0};
    s = run_rounds(&x, &report);
    if (s == LITRYN_OK && report.result && x.left.length)
    {
        s = litryn_vector_append(&report.result->left_out, x.left.data, x.left.length);
    }
    report.evaluations = x.evaluations;
    if (s == LITRYN_OK)
    {
        *out = report;
    }
    else
    {
        litryn_document_destroy(report.result);
        litryn_document_report_release(&report);
    }
    rounds_destroy(&x);
    return s;
}

struct litryn_document_semantics
{
    litryn_allocator allocator;
    size_t references, calls;
    litryn_u64 revision;
    litryn_authored_result *authored; /* What the index is of, shared; NULL: the caller's. */
    /* What else its calls may read: the children of the file's root that hold no text
     * (litryn_authored_handle), the project's files and the trust. */
    litryn_vector declarations;
    litryn_publishing_outside outside;
    bool untrusted;
    const litryn_semantic_numbers *written; /* What the index is of, as it is written: held. */
    litryn_semantic_index index;
    litryn_vector pictures; /* litryn_publishing_picture, their spellings the index's. */
    litryn_publishing_pictures drawn;
    litryn_vector stopped; /* litryn_content_stand_in, their words the index's. */
    litryn_content_stand_ins stand_ins;
};

/* A picture a call made, `first` the first call that made one spelled alike; of both the place and,
 * their `occurrence`, the number of the picture as the texts are read. */
typedef struct drawing
{
    litryn_publishing_picture row;
    litryn_authored_origin first;
} drawing;

static int made_order(const litryn_authored_origin *a, const litryn_authored_origin *b)
{
    const litryn_u64 x[] = {a->source_entry, a->start, a->occurrence};
    const litryn_u64 y[] = {b->source_entry, b->start, b->occurrence};
    size_t i = 0;
    while (i < 2 && x[i] == y[i])
    {
        ++i;
    }
    return (x[i] > y[i]) - (x[i] < y[i]);
}

static int spelled_order(const litryn_publishing_picture *a, const litryn_publishing_picture *b)
{
    const size_t shorter = a->length < b->length ? a->length : b->length;
    const int bytes = shorter ? memcmp(a->spelling, b->spelling, shorter) : 0;
    return bytes ? bytes : (a->length > b->length) - (a->length < b->length);
}

static int alike_order(const void *a, const void *b)
{
    const drawing *x = a;
    const drawing *y = b;
    const int spelled = spelled_order(&x->row, &y->row);
    return spelled ? spelled : made_order(&x->row.call, &y->row.call);
}

static int drawing_order(const void *a, const void *b)
{
    const drawing *x = a;
    const drawing *y = b;
    const int first = made_order(&x->first, &y->first);
    return first ? first : made_order(&x->row.call, &y->row.call);
}

/* The pictures calls made (litryn_publishing_pictures), each call's of a spelling once, in text
 * when any call set that spelling there. */
static litryn_result pictures_gather(litryn_document_semantics *h)
{
    litryn_vector all;
    litryn_result s = litryn_vector_init(&all, h->allocator, sizeof(drawing), _Alignof(drawing));
    litryn_semantic_records_cursor at = {0};
    litryn_authored_origin call;
    const litryn_semantic_drawing *d = litryn_semantic_next_drawing(&h->index, &at, &call);
    for (; s == LITRYN_OK && d; d = litryn_semantic_next_drawing(&h->index, &at, &call))
    {
        call.occurrence = (litryn_u32)all.length;
        const drawing made = {
            .row = {
                .spelling = d->spelling, .length = d->length, .call = call, .in_text = d->in_text}};
        s = litryn_vector_append(&all, &made, 1);
    }
    drawing *items = all.data;
    if (all.length > 1)
    {
        qsort(items, all.length, sizeof(*items), alike_order);
    }
    size_t kept = 0;
    for (size_t i = 0; i < all.length;)
    {
        const drawing first = items[i];
        const size_t begun = kept;
        bool in_text = false;
        for (; i < all.length && !spelled_order(&first.row, &items[i].row); ++i)
        {
            in_text = in_text || items[i].row.in_text;
            if (kept == begun || items[kept - 1].row.call.start != items[i].row.call.start ||
                items[kept - 1].row.call.source_entry != items[i].row.call.source_entry)
            {
                items[kept++] = items[i];
            }
        }
        for (size_t k = begun; k < kept; ++k)
        {
            items[k].row.spelling = first.row.spelling;
            items[k].row.in_text = in_text;
            items[k].first = first.row.call;
        }
    }
    if (kept > 1)
    {
        qsort(items, kept, sizeof(*items), drawing_order);
    }
    s = s == LITRYN_OK ? litryn_vector_reserve_exact(&h->pictures, kept) : s;
    for (size_t k = 0; s == LITRYN_OK && k < kept; ++k)
    {
        items[k].row.call.occurrence = (litryn_u32)(k + 1);
        s = litryn_vector_append(&h->pictures, &items[k].row, 1);
    }
    litryn_vector_destroy(&all);
    h->drawn = (litryn_publishing_pictures){.items = h->pictures.data, .count = h->pictures.length};
    return s;
}

static int stand_in_order(const void *a, const void *b)
{
    const litryn_u64 x = ((const litryn_content_stand_in *)a)->call.index;
    const litryn_u64 y = ((const litryn_content_stand_in *)b)->call.index;
    return (x > y) - (x < y);
}

/* The calls not run to their end (litryn_semantic_next_stopped), each standing as its bytes: the
 * first to meet a limit of its command's for that problem, the others with none of their own. */
static litryn_result stopped_gather(litryn_document_semantics *h,
                                    const litryn_authored_result *authored, litryn_u64 since)
{
    litryn_semantic_records_cursor at = {0};
    size_t item;
    const litryn_semantic_stopped *x = litryn_semantic_next_stopped(&h->index, &at, &item);
    litryn_result s = LITRYN_OK;
    for (; s == LITRYN_OK && x; x = litryn_semantic_next_stopped(&h->index, &at, &item))
    {
        litryn_content_stand_in in = {.call = x->call,
                                      .listed = !x->words,
                                      .issue = {.kind = LITRYN_SEMANTIC_CALL_IN_ERROR,
                                                .code = LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                        (unsigned)LITRYN_PUBLISHING_HINT_LUA_LIMIT,
                                                .label = x->words ? x->words : ""}};
        s = litryn_authored_result_whole(authored, x->call, &in.issue.origin);
        s = s == LITRYN_OK ? litryn_vector_append(&h->stopped, &in, 1) : s;
    }
    if (h->stopped.length > 1)
    {
        qsort(h->stopped.data, h->stopped.length, sizeof(litryn_content_stand_in), stand_in_order);
    }
    h->stand_ins = (litryn_content_stand_ins){.items = h->stopped.data,
                                              .count = h->stopped.length,
                                              .since = h->stopped.length ? since : 0};
    return s;
}

/* What the edits since a collection made of a story's parts: `made` of those read anew, from
 * `shown` on, in place of its parts [first, first + was) there. */
typedef struct shown_change
{
    size_t story, first, was, shown, made;
} shown_change;

/* The semantics of a document being collected: `request` is the caller's, of the story whose items
 * are being read. */
typedef struct collection
{
    litryn_document_request request;
    coordinator c;
    bool prepared; /* What its calls run with is (prepare_calls). */
    /* The collection all but the changes is taken from, NULL for none; which of its stories each
     * is (size_t, SIZE_MAX for a new one); and the changes, by story, in order and apart, with the
     * parts read anew (const litryn_semantic_facts *, held). */
    const litryn_document_semantics *last;
    litryn_vector stories, changes, shown;
    /* The text being read, null for one that is new; and what the edits since touched of text
     * `found_of`, told once that is asked. */
    litryn_authored_handle text, found_of;
    litryn_authored_changes found;
    /* The last collection's calls not run to their end, read as far as the changes have come: the
     * next, in item `before` of its index, NULL for none. `stands`: no edit has changed how a call
     * it left as it was stands there, or of which commands no more calls are run after it. */
    litryn_semantic_records_cursor reached;
    const litryn_semantic_stopped *next;
    size_t before;
    bool stands;
} collection;

/* Parts [first, end) of a story of the graph's index appended to `parts`, held, each that
 * evaluation has a say in as it shows. LITRYN_ERROR_LIMIT where a call is refused. */
static litryn_result show_parts(collection *k, size_t story, size_t first, size_t end,
                                litryn_vector *parts)
{
    const litryn_publishing *graph = k->request.document.publishing;
    const litryn_semantic_index *written = litryn_publishing_semantics(graph);
    const litryn_semantic_story *of = (const litryn_semantic_story *)written->stories.data + story;
    const litryn_semantic_names names = {.read = litryn_publishing_name_read, .context = graph};
    const size_t had = parts->length;
    k->request.document.story = of->story;
    litryn_result s = litryn_semantic_numbers_parts(written->numbers, story, first, end, parts);
    const litryn_semantic_facts **part = parts->data;
    for (size_t i = had; s == LITRYN_OK && of->calls && i < parts->length; ++i)
    {
        if (!litryn_semantic_facts_open(part[i], &names, of->story))
        {
            continue;
        }
        s = k->prepared ? LITRYN_OK : prepare_calls(&k->c);
        k->prepared = true;
        s = s == LITRYN_OK && k->c.report.outcome == LITRYN_DOCUMENT_EVALUATED
                ? show_part(&k->c, part + i)
                : s;
        s = s == LITRYN_OK && k->c.report.outcome != LITRYN_DOCUMENT_EVALUATED ? LITRYN_ERROR_LIMIT
                                                                               : s;
    }
    return s;
}

/* The parts of a story of the graph's index as it shows (litryn_semantic_request.parts): those of
 * the last collection with the changed ones in their places. */
static litryn_result shown_parts(void *user, size_t story, litryn_vector *parts, bool *held)
{
    collection *k = user;
    *held = true;
    if (!k->last)
    {
        return show_parts(k, story, 0, SIZE_MAX, parts);
    }
    const size_t from = ((const size_t *)k->stories.data)[story];
    const shown_change *e = k->changes.data;
    const shown_change *end = e + k->changes.length;
    const litryn_semantic_facts *const *shown = k->shown.data;
    size_t taken = 0; /* Of the parts of story `from`. */
    litryn_result s = LITRYN_OK;
    for (; s == LITRYN_OK && e < end; ++e)
    {
        if (e->story != story)
        {
            continue;
        }
        s = from != SIZE_MAX ? litryn_semantic_numbers_parts(k->last->index.numbers, from, taken,
                                                             e->first, parts)
                             : s;
        taken = e->first + e->was;
        s = s == LITRYN_OK && e->made ? litryn_vector_append(parts, shown + e->shown, e->made) : s;
        for (size_t i = 0; s == LITRYN_OK && i < e->made; ++i)
        {
            litryn_semantic_facts_hold(shown[e->shown + i]);
        }
    }
    return s == LITRYN_OK && from != SIZE_MAX
               ? litryn_semantic_numbers_parts(k->last->index.numbers, from, taken, SIZE_MAX, parts)
               : s;
}

/* Whether declaration `node` of the file's root is one that holds text or pages, which no call
 * reads. */
static litryn_result holds_text(const litryn_content_document_context *d,
                                litryn_authored_handle node, bool *out)
{
    static const char *const names[] = {"paginate", "story", "page"};
    litryn_authored_node_info info;
    litryn_authored_construct_info construct = {0};
    litryn_authored_origin name = {0};
    size_t segments = 0;
    char spelled[8];
    *out = false;
    litryn_result s = litryn_authored_result_node(d->authored, node, &info);
    if (s != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return s;
    }
    s = litryn_authored_result_construct(d->authored, node, &construct);
    s = s == LITRYN_OK
            ? litryn_authored_result_name_segment_count(d->authored, construct.name, &segments)
            : s;
    if (s != LITRYN_OK || segments != 1)
    {
        return s;
    }
    s = litryn_authored_result_name_segment(d->authored, construct.name, 0, &name);
    if (s != LITRYN_OK || name.length > sizeof(spelled))
    {
        return s;
    }
    s = litryn_authored_result_copy_origin(d->authored, &name, d->source_id, d->source, spelled);
    for (size_t i = 0; s == LITRYN_OK && i < sizeof(names) / sizeof(*names); ++i)
    {
        *out = *out || (strlen(names[i]) == name.length && !memcmp(names[i], spelled, name.length));
    }
    return s;
}

/* The declarations of the file's root that hold no text, `last`'s where an edit since reached none
 * of them. */
static litryn_result declarations_list(const litryn_content_document_context *d,
                                       const litryn_document_semantics *last, litryn_vector *out)
{
    if (last)
    {
        return last->declarations.length
                   ? litryn_vector_append(out, last->declarations.data, last->declarations.length)
                   : LITRYN_OK;
    }
    litryn_authored_handle root;
    litryn_authored_node_info info = {0};
    litryn_result s = litryn_authored_result_root_content(d->authored, &root);
    s = s == LITRYN_OK ? litryn_authored_result_node(d->authored, root, &info) : s;
    for (size_t i = 0; s == LITRYN_OK && i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        bool text = false;
        s = litryn_authored_result_child(d->authored, root, i, &child);
        s = s == LITRYN_OK ? holds_text(d, child, &text) : s;
        s = s == LITRYN_OK && !text ? litryn_vector_append(out, &child, 1) : s;
    }
    return s;
}

/* Whether the edits since `last` left every declaration its calls may read as it was: what differs
 * at the file's root held text and holds it. */
static litryn_result declarations_stand(const collection *k, const litryn_document_semantics *last,
                                        litryn_authored_changes *found, bool *stand)
{
    const litryn_content_document_context *d = &k->request.document;
    const litryn_authored_handle *read = last->declarations.data;
    litryn_authored_handle was;
    litryn_authored_handle now;
    litryn_result s = litryn_authored_result_root_content(last->authored, &was);
    s = s == LITRYN_OK ? litryn_authored_result_root_content(d->authored, &now) : s;
    s = s == LITRYN_OK ? litryn_authored_reuse_changes(last->authored, was, d->authored, now,
                                                       litryn_authored_handle_null(), found)
                       : s;
    *stand = s == LITRYN_OK && found->stated;
    size_t shift = 0; /* Of the children after a change, modulo SIZE_MAX + 1. */
    const litryn_authored_child_change *e = found->children.data;
    for (size_t i = 0; s == LITRYN_OK && *stand && i < found->children.length; ++i)
    {
        litryn_authored_handle child;
        for (size_t at = 0; s == LITRYN_OK && *stand && at < e[i].was; ++at)
        {
            s = litryn_authored_result_child(last->authored, was, e[i].first + at, &child);
            for (size_t n = 0; s == LITRYN_OK && *stand && n < last->declarations.length; ++n)
            {
                *stand = !litryn_authored_handle_equal(read[n], child);
            }
        }
        for (size_t at = 0; s == LITRYN_OK && *stand && at < e[i].made; ++at)
        {
            s = litryn_authored_result_child(d->authored, now, e[i].first + shift + at, &child);
            s = s == LITRYN_OK ? holds_text(d, child, stand) : s;
        }
        shift += e[i].made - e[i].was;
    }
    return s;
}

/* Whether an edit since the last collection touched a call of it: a handle alone does not say so,
 * since a call made in the shape of the one it replaces has its handle
 * (litryn_authored_reuse_splice). */
static litryn_result call_touched(collection *k, litryn_authored_handle call, bool *out)
{
    litryn_authored_origin o = {0};
    *out = true;
    if (!litryn_authored_handle_is_valid(k->text) ||
        litryn_authored_result_whole(k->last->authored, call, &o) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (o.source_entry)
    {
        *out = false; /* A book's other files are what they were, where changes are stated. */
        return LITRYN_OK;
    }
    litryn_result s = LITRYN_OK;
    if (!litryn_authored_handle_equal(k->text, k->found_of))
    {
        s = litryn_authored_reuse_changes(k->last->authored, k->text, k->request.document.authored,
                                          k->text, litryn_authored_handle_null(), &k->found);
        s = s == LITRYN_OK && !k->found.stated ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        k->found_of = s == LITRYN_OK ? k->text : litryn_authored_handle_null();
    }
    const litryn_edit_index edits = {.range = k->found.touched.data,
                                     .count = s == LITRYN_OK ? k->found.touched.length : 0};
    *out = litryn_edit_index_splits(&edits, litryn_edit_index_begun(&edits, o.start), o.start,
                                    o.length);
    return s;
}

/* The last collection's calls not run to their end read up to item `end` of its index, in `were`
 * and `told` where what holds them is read anew; before that, the commands stopped at them are. */
static litryn_result stopped_reach(collection *k, size_t end, bool anew)
{
    stopped_calls *stopped = &k->c.stopped;
    litryn_result s = LITRYN_OK;
    while (s == LITRYN_OK && k->next && k->before < end)
    {
        litryn_semantic_stopped was = *k->next;
        const bool told = was.words != NULL;
        bool touched = false;
        s = anew ? call_touched(k, was.call, &touched) : s;
        s = s == LITRYN_OK && anew && !touched ? litryn_vector_append(&stopped->were, &was, 1) : s;
        was.words = touched ? NULL : was.words;
        s = s != LITRYN_OK || !told ? s
            : anew                  ? litryn_vector_append(&stopped->told, &was, 1)
                                    : litryn_vector_append(&stopped->commands, &was.command, 1);
        k->next = litryn_semantic_next_stopped(&k->last->index, &k->reached, &k->before);
    }
    return s;
}

/* Whether the parts read anew, from `first` of `shown` on, leave each call the edits did not touch
 * standing as it stood in the last collection, and stop the commands that were stopped there, those
 * from `had` on. */
static litryn_result stopped_same(collection *k, size_t first, size_t had, bool *out)
{
    const litryn_semantic_stopped *were = k->c.stopped.were.data;
    const litryn_semantic_stopped *told = k->c.stopped.told.data;
    const char *const *commands = k->c.stopped.commands.data;
    const size_t count = k->c.stopped.told.length;
    size_t at = 0; /* Of `were`. */
    bool same = k->c.stopped.commands.length - had == count;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; same && i < count; ++i)
    {
        same = !strcmp(commands[had + i], told[i].command);
    }
    for (size_t i = first; same && i < k->shown.length; ++i)
    {
        const litryn_semantic_facts *f = ((const litryn_semantic_facts *const *)k->shown.data)[i];
        for (size_t j = 0; s == LITRYN_OK && same && j < f->stopped_count; ++j)
        {
            const litryn_semantic_stopped *x = &f->stopped[j];
            bool touched = true;
            s = litryn_authored_reuse_node_live(k->last->authored, x->call.index)
                    ? call_touched(k, x->call, &touched)
                    : s;
            if (!touched)
            {
                same = at < k->c.stopped.were.length &&
                       litryn_authored_handle_equal(were[at].call, x->call) &&
                       !were[at].words == !x->words;
                ++at;
            }
        }
    }
    *out = same && at == k->c.stopped.were.length;
    return s;
}

/* What of story `story` differs from the last's story `from`, SIZE_MAX for none, read anew. */
static litryn_result show_change(collection *k, size_t story, size_t from,
                                 const litryn_semantic_difference *d)
{
    shown_change change = {.story = story, .first = d->first, .was = d->was};
    change.shown = k->shown.length;
    const size_t before =
        from == SIZE_MAX ? 0 : litryn_semantic_items_before(&k->last->index, from, d->first);
    k->c.stopped.were.length = 0;
    k->c.stopped.told.length = 0;
    litryn_result s = stopped_reach(k, before, false);
    s = s == LITRYN_OK ? stopped_reach(k, before + d->was, true) : s;
    const size_t had = k->c.stopped.commands.length;
    bool same = false;
    s = s == LITRYN_OK ? show_parts(k, story, d->at, d->at + d->made, &k->shown) : s;
    s = s == LITRYN_OK ? stopped_same(k, change.shown, had, &same) : s;
    k->stands = k->stands && same;
    change.made = k->shown.length - change.shown;
    return s == LITRYN_OK && (change.was || change.made)
               ? litryn_vector_append(&k->changes, &change, 1)
               : s;
}

/* What of a story of the graph's index is no part of what `k->last` was read from, read anew. */
static litryn_result story_changes(collection *k, size_t story)
{
    const litryn_semantic_index *now = litryn_publishing_semantics(k->request.document.publishing);
    const litryn_authored_handle body =
        ((const litryn_semantic_story *)now->stories.data)[story].body;
    const size_t from = litryn_semantic_numbers_story(k->last->written, story, body);
    litryn_result s = litryn_vector_append(&k->stories, &from, 1);
    k->stands = k->stands && (from == story || !k->last->stand_ins.count);
    k->text = from == SIZE_MAX ? litryn_authored_handle_null() : body;
    litryn_vector differ;
    const litryn_semantic_difference all = {.made = SIZE_MAX};
    const litryn_result begun =
        litryn_vector_init(&differ, k->c.allocator, sizeof(litryn_semantic_difference),
                           _Alignof(litryn_semantic_difference));
    s = s == LITRYN_OK ? begun : s;
    s = s != LITRYN_OK ? s
        : from != SIZE_MAX
            ? litryn_semantic_numbers_differ(k->last->written, from, now->numbers, story, &differ)
            : litryn_vector_append(&differ, &all, 1);
    for (size_t i = 0; s == LITRYN_OK && k->stands && i < differ.length; ++i)
    {
        s = show_change(k, story, from, (const litryn_semantic_difference *)differ.data + i);
    }
    litryn_vector_destroy(&differ);
    return s;
}

/* What of `last` the collection takes: all but what the edits since touched, and nothing where its
 * calls would not make now what they made then, or an edit changed which of those it did not touch
 * are run: a command's after the first of them to meet a limit are not (SCRIPTING "Limits of one
 * call"). */
static litryn_result take_collected(collection *k, const litryn_document_semantics *last)
{
    const litryn_publishing_outside *outside = &k->c.report.identity.outside;
    if (!last || !last->authored || last->untrusted != k->request.untrusted ||
        last->outside.files != outside->files ||
        last->outside.lua_stands_in != outside->lua_stands_in || !k->c.unlimited)
    {
        return LITRYN_OK;
    }
    bool stand = false;
    litryn_result s = declarations_stand(k, last, &k->found, &stand);
    k->last = stand ? last : NULL;
    const size_t count =
        litryn_publishing_semantics(k->request.document.publishing)->stories.length;
    k->stands = stand && (count == last->index.stories.length || !last->stand_ins.count);
    k->next = litryn_semantic_next_stopped(&last->index, &k->reached, &k->before);
    for (size_t i = 0; s == LITRYN_OK && k->stands && i < count; ++i)
    {
        s = story_changes(k, i);
    }
    k->last = k->stands ? k->last : NULL;
    k->c.stopped.told.length = 0;
    k->c.stopped.commands.length = k->last ? k->c.stopped.commands.length : 0;
    return s;
}

/* The changes as the index's edits, where the stories are the last's. */
static litryn_result index_splices(const collection *k, litryn_vector *splices)
{
    const shown_change *e = k->changes.data;
    const litryn_semantic_facts *const *shown = k->shown.data;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < k->changes.length; ++i)
    {
        const litryn_semantic_splice splice = {.story = e[i].story,
                                               .first = e[i].first,
                                               .was = e[i].was,
                                               .count = e[i].made,
                                               .parts = e[i].made ? shown + e[i].shown : NULL};
        s = litryn_vector_append(splices, &splice, 1);
    }
    return s;
}

/* The index of what the graph's stories show, its calls run by `k`. */
static litryn_result semantics_collect(collection *k, const litryn_document_semantics *last,
                                       litryn_document_semantics *h)
{
    const litryn_content_document_context *d = &k->request.document;
    const litryn_semantic_index *written = litryn_publishing_semantics(d->publishing);
    litryn_result s = litryn_publishing_setup(d->publishing, d->authored, &k->c.report.setup);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_vector splices;
    s = litryn_vector_init(&splices, k->c.allocator, sizeof(litryn_semantic_splice),
                           _Alignof(litryn_semantic_splice));
    s = s == LITRYN_OK ? take_collected(k, last) : s;
    s = s == LITRYN_OK && h->authored ? declarations_list(d, k->last, &h->declarations) : s;
    /* Stories in another order are no edit of the last index: every piece is made again. */
    const size_t *from = k->stories.data;
    bool spliced = k->last && k->last->index.stories.length == k->stories.length;
    for (size_t i = 0; spliced && i < k->stories.length; ++i)
    {
        spliced = from[i] == i;
    }
    s = s == LITRYN_OK && spliced ? index_splices(k, &splices) : s;
    const litryn_semantic_request request = {
        .from = {.source = d->source, .id = d->source_id, .authored = d->authored},
        .stories = written->stories.data,
        .count = written->stories.length,
        .names = {litryn_publishing_name_read, litryn_publishing_names_all, d->publishing},
        .elements = {litryn_publishing_element_declared, litryn_publishing_element_names,
                     d->publishing},
        .parts = shown_parts,
        .user = k,
        .last = spliced ? k->last->index.numbers : NULL,
        .spliced = spliced,
        .splices = splices.data,
        .splice_count = splices.length};
    s = s == LITRYN_OK ? litryn_semantic_index_build(&h->index, &request) : s;
    s = s == LITRYN_OK ? pictures_gather(h) : s;
    s = s == LITRYN_OK
            ? stopped_gather(h, d->authored,
                             k->last ? k->last->stand_ins.since : k->request.revision + 1)
            : s;
    h->calls = k->c.result->work.callbacks;
    litryn_vector_destroy(&splices);
    return s;
}

/* Nothing collected yet: the graph's styles, which number what calls make too, their names held
 * again in an index that outlives the graph's. */
static litryn_result semantics_begin(litryn_document_semantics *h,
                                     const litryn_content_document_context *d)
{
    litryn_result s = litryn_semantic_index_init(&h->index, h->allocator);
    s = s == LITRYN_OK
            ? litryn_vector_init(&h->pictures, h->allocator, sizeof(litryn_publishing_picture),
                                 _Alignof(litryn_publishing_picture))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&h->stopped, h->allocator, sizeof(litryn_content_stand_in),
                                 _Alignof(litryn_content_stand_in))
            : s;
    s = s == LITRYN_OK
            ? litryn_vector_init(&h->declarations, h->allocator, sizeof(litryn_authored_handle),
                                 _Alignof(litryn_authored_handle))
            : s;
    s = s == LITRYN_OK && litryn_authored_result_has_locators(d->authored)
            ? litryn_authored_reuse_share(d->authored, &h->authored)
            : s;
    const litryn_vector *styles = &litryn_publishing_semantics(d->publishing)->styles;
    for (size_t i = 0; s == LITRYN_OK && i < styles->length; ++i)
    {
        litryn_semantic_style copied = ((const litryn_semantic_style *)styles->data)[i];
        s = litryn_held_text_copy(&h->index.text, copied.id, &copied.id);
        s = s == LITRYN_OK ? litryn_held_text_copy(&h->index.text, copied.kind, &copied.kind) : s;
        s = s == LITRYN_OK
                ? litryn_semantic_index_hold(&h->index, copied.numbering.format,
                                             copied.numbering.length, &copied.numbering.format)
                : s;
        s = s == LITRYN_OK ? litryn_vector_append(&h->index.styles, &copied, 1) : s;
    }
    return s;
}

/* What a collection held of the parts read anew. */
static void collection_end(collection *k)
{
    litryn_semantic_facts_drop_all(&k->shown);
    litryn_authored_changes_destroy(&k->found);
    litryn_vector_destroy(&k->shown);
    litryn_vector_destroy(&k->changes);
    litryn_vector_destroy(&k->stories);
}

litryn_result litryn_document_semantics_collect(litryn_allocator allocator,
                                                const litryn_document_request *r,
                                                const litryn_document_semantics *last,
                                                litryn_document_semantics **out)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out || !r->document.publishing)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    const litryn_semantic_index *written = litryn_publishing_semantics(r->document.publishing);
    if (!written->calls)
    {
        return LITRYN_OK;
    }
    collection k = {.request = *r,
                    .text = litryn_authored_handle_null(),
                    .found_of = litryn_authored_handle_null()};
    k.request.document.semantics = NULL;
    k.request.document.stand_ins = NULL;
    k.request.document.story = SIZE_MAX;
    litryn_document_semantics *held = NULL;
    litryn_result s = request_checked(allocator, &k.request);
    s = s == LITRYN_OK ? litryn_allocate(allocator, sizeof(*held),
                                         _Alignof(litryn_document_semantics), (void **)&held)
                       : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    *held = (litryn_document_semantics){.allocator = allocator, .references = 1};
    s = semantics_begin(held, &r->document);
    s = s == LITRYN_OK ? evaluation_begin(allocator, &k.request, true, &k.c) : s;
    if (k.c.result)
    {
        k.c.stops = true;
        bind_names(&k.c);
        s = s == LITRYN_OK
                ? litryn_vector_init(&k.stories, k.c.allocator, sizeof(size_t), _Alignof(size_t))
                : s;
        s = s == LITRYN_OK ? litryn_vector_init(&k.changes, k.c.allocator, sizeof(shown_change),
                                                _Alignof(shown_change))
                           : s;
        s = s == LITRYN_OK
                ? litryn_vector_init(&k.shown, k.c.allocator, sizeof(const litryn_semantic_facts *),
                                     _Alignof(const litryn_semantic_facts *))
                : s;
        s = s == LITRYN_OK ? litryn_authored_changes_init(&k.found, k.c.allocator) : s;
        held->outside = k.c.report.identity.outside;
        held->untrusted = r->untrusted;
        held->revision = r->revision;
        s = s == LITRYN_OK ? semantics_collect(&k, last, held) : s;
        collection_end(&k);
        s = evaluation_end(&k.c, s);
    }
    litryn_document_destroy(k.c.result);
    litryn_document_report_release(&k.c.report);
    if (s != LITRYN_OK || k.c.report.outcome != LITRYN_DOCUMENT_EVALUATED)
    {
        litryn_document_semantics_release(held);
        return s;
    }
    held->index.authored = held->authored ? held->authored : r->document.authored;
    held->written = written->numbers;
    litryn_semantic_numbers_hold(held->written);
    *out = held;
    return LITRYN_OK;
}

void litryn_document_semantics_read(litryn_content_document_context *document,
                                    const litryn_document_semantics *now,
                                    const litryn_document_semantics *last)
{
    if (now)
    {
        document->semantics = &now->index;
        document->semantic_last = last ? last->index.numbers : NULL;
        document->semantic_revision = last ? last->revision : 0;
    }
    document->pictures = litryn_document_semantics_pictures(now);
    document->stand_ins = litryn_document_semantics_stopped(now);
}

bool litryn_document_semantics_equal(const litryn_document_semantics *a,
                                     const litryn_document_semantics *b)
{
    bool same =
        a->drawn.count == b->drawn.count && litryn_semantic_index_equal(&a->index, &b->index);
    for (size_t i = 0; same && i < a->drawn.count; ++i)
    {
        const litryn_publishing_picture *x = &a->drawn.items[i];
        const litryn_publishing_picture *y = &b->drawn.items[i];
        same = !spelled_order(x, y) && x->in_text == y->in_text &&
               x->call.source_entry == y->call.source_entry && x->call.start == y->call.start &&
               x->call.length == y->call.length;
    }
    return same;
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

const litryn_content_stand_ins *
litryn_document_semantics_stopped(const litryn_document_semantics *h)
{
    return h && h->stand_ins.count ? &h->stand_ins : NULL;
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
        litryn_vector_destroy(&h->stopped);
        litryn_vector_destroy(&h->declarations);
        litryn_semantic_numbers_drop(h->written);
        litryn_authored_result_destroy(h->authored);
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
    results_drop(&r->calls);
    litryn_vector_destroy(&r->calls);
    litryn_vector_destroy(&r->left_out);
    litryn_held_text_destroy(&r->names);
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

static const litryn_text_sequence *text_of(const litryn_document_result *r)
{
    return litryn_text_itemization_chunks(litryn_content_realization_items(r->realized));
}

/* So many of a kind of what a result's text calls. */
static size_t called_count(const litryn_document_result *r, litryn_text_called what)
{
    return r ? litryn_text_sequence_called(text_of(r), what) : 0;
}

bool litryn_document_shows_calls(const litryn_document_result *r)
{
    return r && !r->untrusted && ran_count(text_of(r));
}

size_t litryn_document_stand_in_count(const litryn_document_result *r)
{
    return called_count(r, r && r->untrusted ? LITRYN_TEXT_CALLS : LITRYN_TEXT_PROBLEMS);
}

size_t litryn_document_problem_count(const litryn_document_result *r)
{
    return called_count(r, LITRYN_TEXT_PROBLEMS);
}

size_t litryn_document_left_out(const litryn_document_result *r)
{
    return r ? r->left_out.length : 0;
}

size_t litryn_document_unknown_count(const litryn_document_result *r)
{
    return called_count(r, LITRYN_TEXT_ISSUES) + litryn_document_left_out(r);
}

litryn_semantic_issue litryn_document_unknown(const litryn_document_result *r, size_t i)
{
    const size_t held = called_count(r, LITRYN_TEXT_ISSUES);
    litryn_content_cursor at = {0};
    return i < held ? litryn_document_issue(text_of(r), &at, i)
                    : ((const litryn_semantic_issue *)r->left_out.data)[i - held];
}

litryn_semantic_issue litryn_document_issue(const litryn_text_sequence *text,
                                            litryn_content_cursor *at, size_t i)
{
    const litryn_content_issue x = litryn_content_issue_at(text, at, i);
    return (litryn_semantic_issue){.kind = (litryn_semantic_issue_kind)x.kind,
                                   .origin = x.origin,
                                   .label = x.label,
                                   .code = x.code};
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
