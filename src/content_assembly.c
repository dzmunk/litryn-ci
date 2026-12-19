#include "content_assembly.h"
#include "command_binding.h"
#include "command_manifest.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include <stdint.h>
#include <string.h>

/* Whether a one-segment command names a value a \\let declares in the document's graph. */
static bool shared_value_named(const litryn_content_assembly *a, litryn_authored_handle node,
                               const litryn_authored_construct_info *call);
/* Whether a command is a use of an \\artwork the document's graph declares. */
static bool artwork_named(const litryn_content_assembly *a,
                          const litryn_authored_construct_info *call);

typedef struct assembly_frame
{
    litryn_assembly_event event;
    litryn_authored_node_info info;
    litryn_content_node native;
    litryn_authored_handle body;
    /* For \\endnotes, which has no gaps: cursor and end bound the endnotes it collects. */
    size_t next, cursor, end;
    litryn_u32 entry; /* The file its gaps are in: a composed root holds several files' children. */
    bool entered, gaps, style, call, heading, leaf, endnotes;
    /* A \\row (`row`) and its body (`trivia`): the rest of a line after the row's opening brace
     * or a `|` is trivia (LANGUAGE §8, FRONTEND "Table cells"), so its body's gaps are read and
     * checked but make no space and open no paragraph (one would stand at the first cell). */
    bool row, trivia;
    /* The text's outermost Content (its wrapping \\block's body, else its own), after whose
     * children the text's footnotes are entered, once each. */
    bool footer;
} assembly_frame;

/* A note met at its mark, entered again after its text (a footnote) or under the \\endnotes that
 * collects it, with the mark's reference fields (a note reached through a forward keeps the
 * forward's), never the text's own. A generated note (doc.footnote, doc.endnote) is its call's
 * native node, `value` and `call` its event's, and `mark` its mark's occurrence. */
typedef struct assembly_note
{
    litryn_authored_handle node;
    bool has_reference, generated;
    size_t reference_call;
    litryn_content_reference reference;
    litryn_content_handle native;
    size_t value, call, mark;
    size_t child; /* The child of the text its mark is in. */
} assembly_note;

typedef struct assembly_call
{
    litryn_assembly_call value;
    bool active, complete;
} assembly_call;

struct litryn_content_assembly
{
    litryn_allocator allocator;
    litryn_assembly_request request;
    litryn_assembly_report report;
    litryn_authored_handle root, configuration;
    /* The pages written in this story's text, when it is a paginate's: their calls are skipped. */
    const litryn_publishing_page *pages;
    size_t page_count, flow;
    litryn_vector stack, events, calls, bindings, slots;
    /* This text's endnotes (assembly_note) as their marks are met; the first `collected` are
     * collected. */
    litryn_vector notes;
    size_t collected;
    /* Its footnotes (assembly_note), in the order their marks are met, entered after its text
     * (their bodies are set at the foot of their references' columns, so their place in the text
     * is no position), and the wrapping \\block's body (empty without one), where they are. */
    litryn_vector footnotes;
    size_t footnoted;
    bool gap_read; /* Resumed after the text's last child: the gap after it read before. */
    litryn_authored_origin wrapper;
    size_t live, preamble_end;
    bool storage_limit, allocation_failed;
    bool paused; /* A resumed walk, before its pause child (litryn_content_assembly_paused). */
};

/* A command's name as the graph spells it, its segments joined by `.`, whole in `name` (empty);
 * false when it has none, the graph is absent or there is no memory to spell it. */
static bool command_name(const litryn_content_assembly *a,
                         const litryn_authored_construct_info *call, litryn_spelling *name,
                         litryn_publishing_view *graph)
{
    const litryn_content_document_context *d = &a->request.document;
    size_t segments = 0;
    if (!d->publishing || !call->has_name ||
        litryn_authored_result_name_segment_count(d->authored, call->name, &segments) !=
            LITRYN_OK ||
        !segments || litryn_publishing_get(d->publishing, graph) != LITRYN_OK)
    {
        return false;
    }
    /* `\\edition`, a library's `\\house.edition` and a record's field `\\card.title`. */
    for (size_t k = 0; k < segments; ++k)
    {
        litryn_authored_origin spelled;
        char *at = NULL;
        if (litryn_authored_result_name_segment(d->authored, call->name, k, &spelled) !=
                LITRYN_OK ||
            (k && litryn_spelling_add(name, ".") != LITRYN_OK) ||
            litryn_spelling_extend(name, spelled.length, &at) != LITRYN_OK ||
            litryn_authored_result_copy_origin(d->authored, &spelled, d->source_id, d->source,
                                               at) != LITRYN_OK)
        {
            return false;
        }
    }
    /* In a library's artwork, `\\edition` is the library's (LANGUAGE §7). */
    litryn_authored_origin at;
    return segments > 1 ||
           (litryn_authored_result_name_segment(d->authored, call->name, 0, &at) == LITRYN_OK &&
            litryn_publishing_library_name(d->publishing, at, name) == LITRYN_OK);
}

static bool shared_value_named(const litryn_content_assembly *a, litryn_authored_handle node,
                               const litryn_authored_construct_info *call)
{
    litryn_publishing_view graph;
    litryn_spelling name;
    litryn_spelling_init(&name, a->allocator);
    (void)node;
    bool found = false;
    if (command_name(a, call, &name, &graph))
    {
        for (size_t i = 0; i < graph.value_count + graph.field_count && !found; ++i)
        {
            const litryn_publishing_value *v =
                i < graph.value_count ? &graph.values[i] : &graph.fields[i - graph.value_count];
            found = !strcmp(v->id, name.bytes);
        }
    }
    litryn_spelling_destroy(&name);
    return found;
}

static bool artwork_named(const litryn_content_assembly *a,
                          const litryn_authored_construct_info *call)
{
    litryn_publishing_view graph;
    litryn_spelling name;
    litryn_spelling_init(&name, a->allocator);
    bool found = false;
    if (command_name(a, call, &name, &graph))
    {
        for (size_t i = 0; i < graph.owner_count && !found; ++i)
        {
            found = graph.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                    !strcmp(graph.owners[i].id, name.bytes);
        }
    }
    litryn_spelling_destroy(&name);
    return found;
}

/* Whether a call is a visual command's that the graph draws as an unnamed artwork holding its
 * visual (LANGUAGE §5, §8, §9): a picture in text, never a call evaluated here. Found by its
 * spelling's key (litryn_publishing_drawn_key), as typography places it. */
static bool drawn_call(const litryn_content_assembly *a, litryn_authored_handle node,
                       const litryn_authored_construct_info *call)
{
    const litryn_content_document_context *d = &a->request.document;
    litryn_publishing_view graph;
    if (call->core_form != LITRYN_AUTHORED_CORE_NONE || !call->has_name || !d->publishing ||
        litryn_publishing_get(d->publishing, &graph) != LITRYN_OK)
    {
        return false;
    }
    bool any = false;
    for (size_t i = 0; i < graph.owner_count && !any; ++i)
    {
        any = graph.owners[i].called;
    }
    litryn_authored_node_info info;
    if (!any || litryn_authored_result_node(d->authored, node, &info) != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin o;
        if (litryn_authored_result_origin(d->authored, node, i, &o) != LITRYN_OK)
        {
            return false;
        }
        if (o.role != LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            continue;
        }
        litryn_spelling key;
        litryn_spelling_init(&key, a->allocator);
        bool drawn = litryn_publishing_drawn_key(a->allocator, d->authored, &o, d->source_id,
                                                 d->source, &key) == LITRYN_OK;
        bool found = false;
        for (size_t k = 0; drawn && k < graph.owner_count && !found; ++k)
        {
            found =
                graph.owners[k].called && litryn_publishing_artwork_is(&graph.owners[k], key.bytes);
        }
        litryn_spelling_destroy(&key);
        return found;
    }
    return false;
}

#define TRY(expr) \
    do \
    { \
        litryn_result s_ = (expr); \
        if (s_ != LITRYN_OK || a->report.outcome != LITRYN_ASSEMBLY_READY) \
            return s_; \
    } while (0)

static litryn_result root_style(const litryn_content_assembly *a, litryn_authored_handle node,
                                bool *out)
{
    *out = false;
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(a->request.document.authored, node, &info));
    if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_name name;
    size_t count;
    TRY(litryn_authored_result_name(a->request.document.authored, node, &name));
    TRY(litryn_authored_result_name_segment_count(a->request.document.authored, name, &count));
    if (count != 1)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin o;
    TRY(litryn_authored_result_name_segment(a->request.document.authored, name, 0, &o));
    char spelled[5];
    if (o.length != sizeof(spelled))
    {
        return LITRYN_OK;
    }
    TRY(litryn_authored_result_copy_origin(a->request.document.authored, &o,
                                           a->request.document.source_id,
                                           a->request.document.source, spelled));
    *out = !memcmp(spelled, "style", sizeof(spelled));
    return LITRYN_OK;
}

static void *allocate(void *user, size_t size, size_t alignment)
{
    litryn_content_assembly *a = user;
    if (size > a->request.limits.storage_bytes - a->live)
    {
        a->storage_limit = true;
        return NULL;
    }
    void *p = NULL;
    if (litryn_allocate(a->allocator, size, alignment, &p) != LITRYN_OK)
    {
        a->allocation_failed = true;
        return NULL;
    }
    a->live += size;
    ++a->report.work.allocations;
    if (a->live > a->report.work.peak_bytes)
    {
        a->report.work.peak_bytes = a->live;
    }
    return p;
}

static void release(void *user, void *p, size_t size, size_t alignment)
{
    litryn_content_assembly *a = user;
    if (p != NULL)
    {
        a->live -= size;
        litryn_deallocate(a->allocator, p, size, alignment);
    }
}

static litryn_result charge(litryn_content_assembly *a, litryn_flow_limit kind, size_t n)
{
    return litryn_flow_charge(&a->report.work.flow, kind, n);
}

static litryn_result refuse(litryn_content_assembly *a, litryn_assembly_outcome outcome,
                            litryn_authored_handle node)
{
    a->report.outcome = outcome;
    a->report.subject = node;
    if (a->stack.length != 0)
    {
        const assembly_frame *f = (const assembly_frame *)a->stack.data + a->stack.length - 1;
        a->report.parent = f->event.parent;
        a->report.call = f->event.call;
    }
    return LITRYN_OK;
}

static litryn_result origin(litryn_content_assembly *a, litryn_authored_handle node,
                            litryn_authored_origin_role role, litryn_authored_origin *out,
                            bool *found)
{
    litryn_authored_node_info info;
    TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
    TRY(litryn_authored_result_node(a->request.document.authored, node, &info));
    *found = false;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(a->request.document.authored, node, i, &o));
        if (o.role == role)
        {
            if (!litryn_authored_result_origin_fits(a->request.document.authored, &o))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            *out = o;
            *found = true;
            break;
        }
    }
    return LITRYN_OK;
}

static litryn_result whole(litryn_content_assembly *a, litryn_authored_handle node,
                           litryn_authored_origin *out)
{
    bool found = false;
    TRY(origin(a, node, LITRYN_AUTHORED_ORIGIN_WHOLE, out, &found));
    return found ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result emit(litryn_content_assembly *a, litryn_assembly_event event)
{
    TRY(charge(a, LITRYN_FLOW_LIMIT_RECORDS, 1));
    return litryn_vector_append(&a->events, &event, 1);
}

static int gap_peek(void *state, size_t ahead)
{
    return litryn_parser_peek(state, ahead);
}

static void gap_advance(void *state, size_t count)
{
    litryn_parser_advance(state, count);
}

/* Only an immediate Content/Paragraph/presentation body's exterior child gaps
 * reach this reader. Whole invocation/header/value extents and Text fragments
 * are excluded. The shared comment automaton keeps interiors opaque. This is a
 * checked source-flow boundary query, not a second markup parser. */
static litryn_result gap(litryn_content_assembly *a, const assembly_frame *f, size_t end)
{
    if (end < f->cursor || end > f->end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = end - f->cursor;
    if (length == 0)
    {
        return LITRYN_OK;
    }
    TRY(charge(a, LITRYN_FLOW_LIMIT_BYTES, length));
    const litryn_authored_origin file = {.source_entry = f->entry};
    const litryn_source *own = litryn_authored_result_origin_source(
        a->request.document.authored, &file, a->request.document.source_id,
        a->request.document.source);
    if (!own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_parser_cursor c;
    TRY(litryn_parser_cursor_init(own, litryn_source_revision(own), &c));
    /* The main file's BOM is its preamble; an included file's gaps start where its text does. */
    bool occupied = f->cursor != 0 && (f->entry || f->cursor != a->preamble_end);
    if (occupied)
    {
        TRY(charge(a, LITRYN_FLOW_LIMIT_BYTES, 1));
        TRY(litryn_parser_cursor_seek(&c, f->cursor - 1));
        int before = litryn_parser_peek(&c, 0);
        occupied = before != '\n' && before != '\r';
        ++a->report.work.gap_bytes;
    }
    TRY(litryn_parser_cursor_seek(&c, f->cursor));
    c.length = end;
    while (c.position < end)
    {
        TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
        const size_t start = c.position;
        const int byte = litryn_parser_peek(&c, 0);
        litryn_assembly_event e = f->event;
        e.parent = f->event.occurrence;
        e.kind = LITRYN_ASSEMBLY_SPACE;
        if (litryn_parser_comment_opens(c))
        {
            litryn_parser_comment_stream(&c, gap_peek, gap_advance);
            occupied = true;
        }
        else
        {
            if (byte == ' ' || byte == '\t')
            {
                do
                {
                    litryn_parser_advance(&c, 1);
                } while (litryn_parser_peek(&c, 0) == ' ' || litryn_parser_peek(&c, 0) == '\t');
            }
            else if (byte == '\r' || byte == '\n')
            {
                litryn_parser_advance(&c, litryn_parser_newline(&c));
                if (!occupied)
                {
                    e.kind = LITRYN_ASSEMBLY_SEPARATOR;
                }
                occupied = false;
            }
            else
            {
                return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
            }
            /* In the gap's own file: an included file's spaces and line ends are its bytes. */
            e.origin = (litryn_authored_origin){.source_entry = f->entry,
                                                .start = start,
                                                .length = c.position - start,
                                                .role = LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT};
            if (!f->trivia)
            {
                TRY(emit(a, e));
            }
        }
        a->report.work.gap_bytes += c.position - start;
    }
    return LITRYN_OK;
}

static size_t slot_for(litryn_u32 key, size_t count)
{
    return (size_t)(key * UINT32_C(2654435761)) & (count - 1);
}

/* Whether a call is the `\\body` of this text, an artwork frame's (litryn_publishing_text_body). */
static bool text_body(const litryn_content_assembly *a, litryn_authored_handle node,
                      litryn_authored_handle *shown)
{
    const litryn_content_document_context *d = &a->request.document;
    bool is = false;
    return d->publishing &&
           litryn_publishing_text_body(d->publishing, d->source, d->source_id, d->authored,
                                       d->story, node, &is, shown) == LITRYN_OK &&
           is;
}

/* Whether a call is a string input's name in this text, an artwork frame's
 * (litryn_publishing_text_input). */
static bool text_input(const litryn_content_assembly *a, litryn_authored_handle node)
{
    const litryn_content_document_context *d = &a->request.document;
    bool is = false;
    const char *shown = NULL;
    return d->publishing &&
           litryn_publishing_text_input(d->publishing, d->source, d->source_id, d->authored,
                                        d->story, node, &is, &shown) == LITRYN_OK &&
           is;
}

/* A paragraph or a body whose problem lies in its text, located by its issue: it reads as written,
 * its text as lowering kept it. */
static bool container(litryn_authored_kind kind)
{
    return kind == LITRYN_AUTHORED_CONTENT || kind == LITRYN_AUTHORED_PARAGRAPH ||
           kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
}

bool litryn_content_assembly_problem(const litryn_content_document_context *document,
                                     litryn_authored_handle node, litryn_authored_node_info info)
{
    return info.kind == LITRYN_AUTHORED_INVALID_CONTENT || info.kind == LITRYN_AUTHORED_MISSING ||
           ((info.flags & LITRYN_AUTHORED_NODE_HAS_ISSUES) != 0 && !container(info.kind)) ||
           (document->stand_in && node.index < document->stand_in_count &&
            (document->stand_in[node.index] & LITRYN_CONTENT_STAND_IN_CALL));
}

static litryn_result call_index(litryn_content_assembly *a, litryn_authored_handle node,
                                size_t parent_call, size_t *out)
{
    size_t *slots = a->slots.data;
    if (a->slots.length != 0)
    {
        size_t s = slot_for(node.index, a->slots.length);
        while (slots[s] != SIZE_MAX)
        {
            TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
            const assembly_call *calls = a->calls.data;
            if (litryn_authored_handle_equal(calls[slots[s]].value.invocation, node))
            {
                *out = slots[s];
                return LITRYN_OK;
            }
            s = (s + 1) & (a->slots.length - 1);
        }
    }
    if (a->calls.length >= a->request.calls)
    {
        a->report.limit = LITRYN_FLOW_LIMIT_RECORDS;
        return refuse(a, LITRYN_ASSEMBLY_LIMIT, node);
    }
    if (a->slots.length == 0 || a->calls.length >= a->slots.length / 2)
    {
        if (a->slots.length > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        const size_t count = a->slots.length == 0 ? 16 : a->slots.length * 2;
        TRY(charge(a, LITRYN_FLOW_LIMIT_RECORDS, count));
        TRY(litryn_vector_reserve(&a->slots, count));
        a->slots.length = count;
        slots = a->slots.data;
        for (size_t i = 0; i < count; ++i)
        {
            slots[i] = SIZE_MAX;
        }
        const assembly_call *calls = a->calls.data;
        for (size_t i = 0; i < a->calls.length; ++i)
        {
            size_t s = slot_for(calls[i].value.invocation.index, count);
            while (slots[s] != SIZE_MAX)
            {
                s = (s + 1) & (count - 1);
            }
            slots[s] = i;
        }
    }
    assembly_call call = {.value = {.invocation = node, .parent_call = parent_call}};
    TRY(whole(a, node, &call.value.whole));
    *out = a->calls.length;
    TRY(charge(a, LITRYN_FLOW_LIMIT_RECORDS, 1));
    TRY(litryn_vector_append(&a->calls, &call, 1));
    size_t s = slot_for(node.index, a->slots.length);
    while (slots[s] != SIZE_MAX)
    {
        s = (s + 1) & (a->slots.length - 1);
    }
    slots[s] = *out;
    ++a->report.work.calls;
    return LITRYN_OK;
}

static litryn_result enter(litryn_content_assembly *a, assembly_frame *f)
{
    TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
    if (f->event.depth > a->request.limits.depth)
    {
        a->report.work.flow.exceeded = LITRYN_FLOW_LIMIT_DEPTH;
        return LITRYN_ERROR_LIMIT;
    }
    if (f->event.depth > a->report.work.depth)
    {
        a->report.work.depth = f->event.depth;
    }
    const litryn_authored_result *authored = a->request.document.authored;
    if (f->event.authored)
    {
        ++a->report.work.authored;
        TRY(litryn_authored_result_node(authored, f->event.node, &f->info));
        const litryn_authored_kind kind = f->info.kind;
        if (litryn_content_assembly_problem(&a->request.document, f->event.node, f->info))
        {
            /* A problem in text (LANGUAGE "Problems and their stand-ins"): asked for as a call,
             * which evaluation answers with its stand-in; nothing inside it is read as text. */
            TRY(call_index(a, f->event.node, f->event.call, &f->event.call));
            assembly_call *record = &((assembly_call *)a->calls.data)[f->event.call];
            if (record->value.value == NULL)
            {
                a->report.call = f->event.call;
                a->report.parent = f->event.parent;
                return refuse(a, LITRYN_ASSEMBLY_NEEDS_CALL, f->event.node);
            }
            if (record->complete)
            {
                ++a->report.work.reused_calls;
            }
            record->active = true;
            f->call = f->event.invocation = true;
        }
        else if (kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info call;
            TRY(litryn_authored_result_construct(authored, f->event.node, &call));
            litryn_authored_handle shown = litryn_authored_handle_null();
            if (call.core_form == LITRYN_AUTHORED_CORE_STYLE ||
                call.core_form == LITRYN_AUTHORED_CORE_BLOCK ||
                call.core_form == LITRYN_AUTHORED_CORE_HEADING ||
                call.core_form == LITRYN_AUTHORED_CORE_CODE ||
                call.core_form == LITRYN_AUTHORED_CORE_LISTING ||
                call.core_form == LITRYN_AUTHORED_CORE_LINK ||
                call.core_form == LITRYN_AUTHORED_CORE_LIST ||
                call.core_form == LITRYN_AUTHORED_CORE_ITEM ||
                call.core_form == LITRYN_AUTHORED_CORE_FIGURE ||
                call.core_form == LITRYN_AUTHORED_CORE_CAPTION ||
                call.core_form == LITRYN_AUTHORED_CORE_TABLE ||
                call.core_form == LITRYN_AUTHORED_CORE_ROW ||
                call.core_form == LITRYN_AUTHORED_CORE_CELL)
            {
                f->style = true;
                f->heading = call.core_form == LITRYN_AUTHORED_CORE_HEADING;
                f->row = call.core_form == LITRYN_AUTHORED_CORE_ROW;
                f->body = litryn_authored_handle_null();
                for (size_t i = 0; i < f->info.entry_count; ++i)
                {
                    TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
                    litryn_authored_entry e;
                    TRY(litryn_authored_result_entry(authored, f->event.node, i, &e));
                    if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    {
                        if (litryn_authored_handle_is_valid(f->body))
                        {
                            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                        }
                        f->body = e.target;
                    }
                }
                if (!litryn_authored_handle_is_valid(f->body))
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_BLANKLINE)
            {
                if (!call.complete || !call.has_name || f->info.flags || f->info.issue_count ||
                    f->info.child_count || f->info.entry_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NOTE && f->event.collected)
            {
                /* Collected by \\endnotes: its body, laid out after its number. */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->body = litryn_authored_handle_null();
                for (size_t i = 0; i < f->info.entry_count; ++i)
                {
                    TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
                    litryn_authored_entry e;
                    TRY(litryn_authored_result_entry(authored, f->event.node, i, &e));
                    if (e.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    {
                        if (litryn_authored_handle_is_valid(f->body))
                        {
                            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                        }
                        f->body = e.target;
                    }
                }
                if (!litryn_authored_handle_is_valid(f->body))
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NOTE)
            {
                /* Its mark, a generated leaf; an endnote's body waits for an \\endnotes. */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                bool footnote = false;
                TRY(litryn_semantic_note_footnote(a->request.document.source,
                                                  a->request.document.source_id, authored,
                                                  f->event.node, &footnote));
                const assembly_note met = {
                    .node = f->event.node,
                    .has_reference = f->event.has_reference,
                    .reference_call = f->event.reference_call,
                    .reference = f->event.reference,
                    .child = a->stack.length > 1
                                 ? ((const assembly_frame *)a->stack.data)[1].event.edge
                                 : SIZE_MAX};
                TRY(litryn_vector_append(footnote ? &a->footnotes : &a->notes, &met, 1));
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                /* Each endnote met since the last \\endnotes, in order (LANGUAGE §8). */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->endnotes = f->style = true;
                f->cursor = a->collected;
                f->end = a->notes.length;
                a->collected = f->end;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NONE && text_input(a, f->event.node))
            {
                /* A string input's name in an artwork frame's text (LANGUAGE §3): a generated
                 * leaf whose text typography resolves, the string its use gives. */
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NONE &&
                     shared_value_named(a, f->event.node, &call))
            {
                /* A \\let value written as a command (LANGUAGE §12, "Names in use"): a
                 * generated leaf whose text typography resolves, a string or a number. */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NONE && artwork_named(a, &call))
            {
                /* A use of an \\artwork in text (LANGUAGE §5): a picture, never a call;
                 * typography places it (a figure's picture) or refuses it where it stands. */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (drawn_call(a, f->event.node, &call))
            {
                /* A visual command's call in text or as a figure's picture (LANGUAGE §9): the
                 * graph draws its visual; typography places it as an artwork's use. Its arguments,
                 * a body among them, are its Lua's, never text. */
                if (!call.complete)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_REF ||
                     call.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
                     call.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
                     call.core_form == LITRYN_AUTHORED_CORE_TODAY ||
                     call.core_form == LITRYN_AUTHORED_CORE_CONTENTS ||
                     call.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL ||
                     call.core_form == LITRYN_AUTHORED_CORE_ANCHORED ||
                     call.core_form == LITRYN_AUTHORED_CORE_EQUATION ||
                     call.core_form == LITRYN_AUTHORED_CORE_BREAK)
            {
                /* Generated leaf: typography resolves its text; no call, no Content. A figure's
                 * picture is a leaf too: its figure reads it, and its body is never text; a
                 * \\break holds none, typography reads its kind. */
                if (!call.complete || !call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NONE &&
                     text_body(a, f->event.node, &shown))
            {
                /* `\\body` in an artwork frame's text (LANGUAGE §3): a scope that changes
                 * nothing, whose body is the use's; nothing for a use without one. */
                f->style = true;
                f->leaf = !litryn_authored_handle_is_valid(shown);
                f->body = shown;
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_NONE)
            {
                TRY(call_index(a, f->event.node, f->event.call, &f->event.call));
                assembly_call *record = &((assembly_call *)a->calls.data)[f->event.call];
                if (record->active)
                {
                    return refuse(a, LITRYN_ASSEMBLY_CYCLE, f->event.node);
                }
                if (record->value.value == NULL)
                {
                    a->report.call = f->event.call;
                    a->report.parent = f->event.parent;
                    return refuse(a, LITRYN_ASSEMBLY_NEEDS_CALL, f->event.node);
                }
                if (record->complete)
                {
                    ++a->report.work.reused_calls;
                }
                record->active = true;
                f->call = f->event.invocation = true;
            }
            else
            {
                return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
            }
        }
        else if (kind == LITRYN_AUTHORED_MATH)
        {
            /* Inline maths: a leaf typography sets as one object; its notation is never text. */
            if (f->info.child_count)
            {
                return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
            }
            f->leaf = true;
        }
        else if (kind != LITRYN_AUTHORED_CONTENT && kind != LITRYN_AUTHORED_PARAGRAPH &&
                 kind != LITRYN_AUTHORED_TEXT && kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR &&
                 kind != LITRYN_AUTHORED_STRONG && kind != LITRYN_AUTHORED_EMPHASIS &&
                 kind != LITRYN_AUTHORED_STRIKE && kind != LITRYN_AUTHORED_UNDERLINE &&
                 kind != LITRYN_AUTHORED_SUPERSCRIPT && kind != LITRYN_AUTHORED_SUBSCRIPT)
        {
            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
        }
        if (!f->call && !f->style && !litryn_command_outer_valid(f->info, true) && !container(kind))
        {
            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
        }
        /* A problem asked for as a call is its stand-in alone: none of its text is read. */
        f->gaps =
            !f->call && (kind == LITRYN_AUTHORED_CONTENT || kind == LITRYN_AUTHORED_PARAGRAPH ||
                         kind == LITRYN_AUTHORED_STRONG || kind == LITRYN_AUTHORED_EMPHASIS ||
                         kind == LITRYN_AUTHORED_STRIKE || kind == LITRYN_AUTHORED_UNDERLINE ||
                         kind == LITRYN_AUTHORED_SUPERSCRIPT || kind == LITRYN_AUTHORED_SUBSCRIPT);
        if (f->gaps)
        {
            litryn_authored_origin extent = {0};
            bool body = false;
            TRY(origin(a, f->event.node, LITRYN_AUTHORED_ORIGIN_BODY, &extent, &body));
            if (!body)
            {
                TRY(whole(a, f->event.node, &extent));
            }
            f->cursor = litryn_authored_handle_equal(f->event.node, a->root) && extent.start == 0
                            ? a->preamble_end
                            : extent.start;
            f->end = extent.start + extent.length;
            f->entry = extent.source_entry;
        }
    }
    else
    {
        ++a->report.work.native;
        const assembly_call *call = &((const assembly_call *)a->calls.data)[f->event.value];
        TRY(litryn_content_inspect(call->value.value, f->event.native, &f->native));
        if (!f->event.collected &&
            (f->native.kind == LITRYN_CONTENT_FOOTNOTE || f->native.kind == LITRYN_CONTENT_ENDNOTE))
        {
            /* doc.footnote and doc.endnote, as \\footnote and \\endnote: here its mark, a leaf;
             * its body is entered again after its text or under an \\endnotes. */
            const assembly_note met = {.generated = true,
                                       .native = f->event.native,
                                       .value = f->event.value,
                                       .call = f->event.call,
                                       .mark = a->report.work.occurrences,
                                       .has_reference = f->event.has_reference,
                                       .reference_call = f->event.reference_call,
                                       .reference = f->event.reference};
            TRY(litryn_vector_append(
                f->native.kind == LITRYN_CONTENT_FOOTNOTE ? &a->footnotes : &a->notes, &met, 1));
            f->leaf = true;
        }
        else if (f->native.kind == LITRYN_CONTENT_ENDNOTES)
        {
            /* doc.endnotes, as \\endnotes: each endnote met since the last one, in order. */
            f->endnotes = true;
            f->cursor = a->collected;
            f->end = a->notes.length;
            a->collected = f->end;
        }
    }
    f->event.occurrence = a->report.work.occurrences++;
    TRY(emit(a, f->event));
    f->entered = true;
    return LITRYN_OK;
}

/* A met note's second ENTER: its body, authored or generated, with its mark's reference fields. */
static void note_event(const assembly_note *met, litryn_assembly_event *event)
{
    event->collected = true;
    event->authored = !met->generated;
    event->node = met->generated ? litryn_authored_handle_null() : met->node;
    if (met->generated)
    {
        event->native = met->native;
        event->value = met->value;
        event->call = met->call;
        event->mark = met->mark;
    }
    event->has_reference = met->has_reference;
    event->reference_call = met->reference_call;
    event->reference = met->reference;
}

static bool same_reference(litryn_content_reference x, litryn_content_reference y)
{
    return x.input_ordinal == y.input_ordinal && x.identity == y.identity &&
           x.version == y.version && x.source_id.value == y.source_id.value &&
           x.revision == y.revision && x.source_length == y.source_length &&
           litryn_authored_handle_equal(x.content, y.content);
}

/* Whether a node is a `\\page(...)` call standing alone, or a paragraph holding only one. */
/* Whether `node` is the call of a page written in this story's paginate text, or a paragraph
 * holding only one: either is skipped, and a paragraph around one continues after it. */
static litryn_result written_page(litryn_content_assembly *a, litryn_authored_handle node,
                                  bool *out)
{
    const litryn_authored_result *authored = a->request.document.authored;
    *out = false;
    if (a->flow == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(litryn_authored_result_node(authored, node, &n));
    litryn_authored_handle call = node;
    if (n.kind == LITRYN_AUTHORED_PARAGRAPH && n.child_count == 1)
    {
        TRY(litryn_authored_result_child(authored, node, 0, &call));
        TRY(litryn_authored_result_node(authored, call, &n));
    }
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    for (size_t p = 0; p < a->page_count && !*out; ++p)
    {
        *out = a->pages[p].inserted == a->flow + 1 &&
               litryn_authored_handle_equal(a->pages[p].call, call);
    }
    return LITRYN_OK;
}

static litryn_result walk(litryn_content_assembly *a)
{
    while (a->stack.length)
    {
        assembly_frame *f = &((assembly_frame *)a->stack.data)[a->stack.length - 1];
        if (!f->entered)
        {
            TRY(enter(a, f));
            if (a->request.resume && a->stack.length == 1)
            {
                /* The text, entered before: its children from the one resumed before, whose gap
                 * was read, numbered on from the ones before. */
                if (!f->event.authored || !f->gaps || a->request.resume_child > f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                --a->events.length;
                a->report.work.occurrences = a->request.resume_occurrence;
                f->next = a->request.resume_child;
                if (f->next == f->info.child_count)
                {
                    /* After its last child, as a walk of it leaves its cursor, the gap after it
                     * read: the bodies of the footnotes asked for. */
                    if (a->wrapper.length)
                    {
                        return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                    }
                    if (f->next)
                    {
                        litryn_authored_handle child;
                        litryn_authored_origin o = {0};
                        TRY(litryn_authored_result_child(a->request.document.authored,
                                                         f->event.node, f->next - 1, &child));
                        TRY(whole(a, child, &o));
                        if (o.source_entry != f->entry || o.start < f->cursor ||
                            o.length > f->end - o.start)
                        {
                            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                        }
                        f->cursor = o.start + o.length;
                    }
                    a->gap_read = true;
                    for (size_t k = 0; k < a->request.footnote_count; ++k)
                    {
                        const assembly_note met = {.node = a->request.footnotes[k],
                                                   .child = SIZE_MAX};
                        TRY(litryn_vector_append(&a->footnotes, &met, 1));
                    }
                }
                else if (a->request.footnote_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                if (f->next && f->next < f->info.child_count)
                {
                    litryn_authored_handle child;
                    litryn_authored_origin o = {0};
                    TRY(litryn_authored_result_child(a->request.document.authored, f->event.node,
                                                     f->next, &child));
                    TRY(whole(a, child, &o));
                    if (o.source_entry != f->entry || o.start < f->cursor || o.start > f->end)
                    {
                        return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                    }
                    f->cursor = o.start;
                }
            }
        }
        const size_t count = f->leaf                                     ? 0
                             : f->endnotes                               ? f->end - f->cursor
                             : f->call || f->style                       ? 1
                             : f->event.authored                         ? f->info.child_count
                             : f->native.kind == LITRYN_CONTENT_AUTHORED ? 1
                             /* Generated maths holds its notation, and a figure's picture its
                              * spelling, no text of the flow. */
                             : f->native.kind == LITRYN_CONTENT_MATH ||
                                     f->native.kind == LITRYN_CONTENT_EQUATION ||
                                     f->native.kind == LITRYN_CONTENT_VISUAL
                                 ? 0
                                 : f->native.child_count;
        if (f->next == count)
        {
            if (f->gaps && !a->gap_read)
            {
                TRY(gap(a, f, f->end));
            }
            a->gap_read = false;
            if (a->request.resume && a->stack.length == 1 && f->next == a->request.pause &&
                a->footnoted >= a->request.footnote_count)
            {
                /* Paused after its last child, or the last body asked for, the gap after it read:
                 * before the next footnote's body. */
                a->paused = true;
                return LITRYN_OK;
            }
            if (!f->footer && a->footnoted < a->footnotes.length && a->wrapper.length &&
                f->event.authored && !f->event.collected && f->info.kind == LITRYN_AUTHORED_CONTENT)
            {
                /* Decided only with footnotes pending: the wrapping \\block's body, the text's
                 * outermost Content, takes them. */
                litryn_authored_origin o = {0};
                TRY(whole(a, f->event.node, &o));
                f->footer = o.start == a->wrapper.start && o.length == a->wrapper.length;
            }
            if (f->footer && a->footnoted < a->footnotes.length)
            {
                /* A footnote, entered again under the text's outermost Content, after its text:
                 * its body after its number, which layout sets at the foot of its reference's
                 * column. */
                if (f->event.depth == SIZE_MAX)
                {
                    return LITRYN_ERROR_OVERFLOW;
                }
                const assembly_note met =
                    ((const assembly_note *)a->footnotes.data)[a->footnoted++];
                assembly_frame note = {.event = {.kind = LITRYN_ASSEMBLY_ENTER,
                                                 .parent = f->event.occurrence,
                                                 .edge = f->next,
                                                 .depth = f->event.depth + 1,
                                                 .value = f->event.value,
                                                 .call = f->event.call}};
                note_event(&met, &note.event);
                TRY(litryn_vector_append(&a->stack, &note, 1));
                continue;
            }
            if (f->call)
            {
                assembly_call *c = &((assembly_call *)a->calls.data)[f->event.call];
                c->active = false;
                c->complete = true;
            }
            if ((!f->event.authored && f->native.kind == LITRYN_CONTENT_HEADING) || f->heading)
            {
                litryn_assembly_event end = f->event;
                end.kind = LITRYN_ASSEMBLY_HEADING_END;
                TRY(emit(a, end));
            }
            --a->stack.length;
            continue;
        }
        if (f->event.depth == SIZE_MAX)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        assembly_frame next = {.event = {.kind = LITRYN_ASSEMBLY_ENTER,
                                         .node = litryn_authored_handle_null(),
                                         .parent = f->event.occurrence,
                                         .edge = f->next,
                                         .depth = f->event.depth + 1,
                                         .value = f->event.value,
                                         .call = f->event.call,
                                         .has_reference = f->event.has_reference,
                                         .reference_call = f->event.reference_call,
                                         .reference = f->event.reference}};
        if (f->endnotes)
        {
            /* Its endnote, entered again under it: never under its mark's paragraph, and with
             * the \\endnotes' reference fields, where its body is. */
            const litryn_assembly_event here = next.event;
            note_event(&((const assembly_note *)a->notes.data)[f->cursor + f->next], &next.event);
            next.event.has_reference = here.has_reference;
            next.event.reference_call = here.reference_call;
            next.event.reference = here.reference;
        }
        else if (f->call)
        {
            const assembly_call *c = &((const assembly_call *)a->calls.data)[f->event.call];
            next.event.value = f->event.call;
            next.event.native = litryn_content_root(c->value.value);
        }
        else if (f->event.authored)
        {
            next.event.authored = true;
            if (f->style)
            {
                next.event.node = f->body;
                next.trivia = f->row;
            }
            else
            {
                TRY(litryn_authored_result_child(a->request.document.authored, f->event.node,
                                                 f->next, &next.event.node));
            }
            if (f->gaps)
            {
                litryn_authored_origin o = {0};
                TRY(whole(a, next.event.node, &o));
                /* An included file's root child: no gap of the main file lies before it. */
                if (o.source_entry == f->entry)
                {
                    TRY(gap(a, f, o.start));
                    if (o.length > f->end - o.start)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    if (a->request.resume && a->stack.length == 1 && f->next == a->request.pause)
                    {
                        /* Paused before it, its gap read. */
                        f->cursor = o.start;
                        a->paused = true;
                        return LITRYN_OK;
                    }
                    f->cursor = o.start + o.length;
                }
            }
            bool declared = false;
            if (litryn_authored_handle_equal(f->event.node, a->root))
            {
                TRY(litryn_command_manifest_is_declaration(
                    a->request.document.source, a->request.document.source_id,
                    a->request.document.authored, next.event.node, &declared));
                if (!declared)
                {
                    /* A root `\\style` declares the document's style; it is read, not called. */
                    TRY(root_style(a, next.event.node, &declared));
                }
            }
            if (litryn_authored_handle_equal(f->event.node, a->root) &&
                (declared || litryn_authored_handle_equal(next.event.node, a->report.setup) ||
                 litryn_authored_handle_equal(next.event.node, a->configuration)))
            {
                ++f->next;
                continue;
            }
            /* A page written inside a paginate's text is placed among its pages, not in its text
             * (LANGUAGE §4 rule 3). */
            bool page = false;
            TRY(written_page(a, next.event.node, &page));
            if (page)
            {
                ++f->next;
                continue;
            }
        }
        else
        {
            const assembly_call *c = &((const assembly_call *)a->calls.data)[f->event.value];
            if (f->native.kind == LITRYN_CONTENT_AUTHORED)
            {
                const litryn_content_reference ref = f->native.reference;
                const litryn_content_binding *bindings = a->bindings.data;
                size_t lo = 0;
                size_t hi = c->value.binding_count;
                while (lo < hi)
                {
                    TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
                    const size_t mid = lo + (hi - lo) / 2;
                    if (bindings[c->value.first_binding + mid].reference.input_ordinal <
                        ref.input_ordinal)
                    {
                        lo = mid + 1;
                    }
                    else
                    {
                        hi = mid;
                    }
                }
                if (lo == c->value.binding_count ||
                    !same_reference(ref, bindings[c->value.first_binding + lo].reference))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                next.event.authored = true;
                next.event.node = ref.content;
                next.event.has_reference = true;
                next.event.reference_call = f->event.call;
                next.event.reference = ref;
                ++a->report.work.references;
            }
            else
            {
                TRY(litryn_content_child(c->value.value, f->event.native, f->next,
                                         &next.event.native));
            }
        }
        ++f->next;
        TRY(litryn_vector_append(&a->stack, &next, 1));
    }
    a->report.outcome = LITRYN_ASSEMBLY_COMPLETE;
    return LITRYN_OK;
}

static litryn_result initialize(litryn_content_assembly *a)
{
    const litryn_allocator bounded = {.user = a, .allocate = allocate, .deallocate = release};
    TRY(litryn_vector_init(&a->stack, bounded, sizeof(assembly_frame), _Alignof(assembly_frame)));
    TRY(litryn_vector_init(&a->events, bounded, sizeof(litryn_assembly_event),
                           _Alignof(litryn_assembly_event)));
    TRY(litryn_vector_init(&a->calls, bounded, sizeof(assembly_call), _Alignof(assembly_call)));
    TRY(litryn_vector_init(&a->bindings, bounded, sizeof(litryn_content_binding),
                           _Alignof(litryn_content_binding)));
    TRY(litryn_vector_init(&a->slots, bounded, sizeof(size_t), _Alignof(size_t)));
    TRY(litryn_vector_init(&a->notes, bounded, sizeof(assembly_note), _Alignof(assembly_note)));
    TRY(litryn_vector_init(&a->footnotes, bounded, sizeof(assembly_note), _Alignof(assembly_note)));
    const litryn_authored_result *authored = a->request.document.authored;
    TRY(litryn_authored_result_root_content(authored, &a->root));
    /* Only the actual source root has a preamble. Keep WHOLE and all source
     * offsets unchanged, and establish column zero after an exact initial BOM. */
    unsigned char prefix[3] = {0};
    const size_t bytes =
        a->request.source_length < sizeof(prefix) ? a->request.source_length : sizeof(prefix);
    TRY(charge(a, LITRYN_FLOW_LIMIT_BYTES, bytes));
    TRY(litryn_source_copy(a->request.document.source, a->request.revision, 0, bytes, prefix));
    a->report.work.preamble_bytes = bytes;
    if (bytes == 3 && prefix[0] == 0xef && prefix[1] == 0xbb && prefix[2] == 0xbf)
    {
        a->preamble_end = 3;
    }
    litryn_authored_configuration_info configuration;
    TRY(litryn_authored_result_configuration(authored, litryn_authored_result_root(authored),
                                             &configuration));
    if (configuration.declaration_count != 0)
    {
        /* One whose arguments' problems the graph left out reads as written without them, and
         * the first configures when later ones were left out (LANGUAGE "Problems and their
         * stand-ins"). */
        if (!configuration.structurally_valid && !a->request.document.publishing)
        {
            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, litryn_authored_result_root(authored));
        }
        litryn_authored_reference ref;
        TRY(litryn_authored_result_reference(authored, litryn_authored_result_root(authored), 1,
                                             &ref));
        a->configuration = ref.target;
    }
    litryn_authored_node_info root;
    TRY(litryn_authored_result_node(authored, a->root, &root));
    for (size_t i = 0; i < root.child_count; ++i)
    {
        TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
        ++a->report.work.root_children;
        litryn_authored_handle child;
        litryn_authored_node_info info;
        TRY(litryn_authored_result_child(authored, a->root, i, &child));
        TRY(litryn_authored_result_node(authored, child, &info));
        if (info.kind == LITRYN_AUTHORED_LUA)
        {
            if (litryn_authored_handle_is_valid(a->report.setup))
            {
                a->report.second_setup = child;
                TRY(whole(a, child, &a->report.second_setup_origin));
                return refuse(a, LITRYN_ASSEMBLY_MULTIPLE_SETUP, child);
            }
            a->report.setup = child;
            TRY(whole(a, child, &a->report.setup_origin));
        }
    }
    litryn_authored_handle selected = a->root;
    a->pages = NULL;
    a->page_count = 0;
    a->flow = SIZE_MAX;
    if (a->request.document.publishing)
    {
        TRY(litryn_publishing_bind(a->request.document.publishing, a->request.document.source,
                                   a->request.document.source_id, authored,
                                   a->request.document.story, &selected));
        /* A paginate's own text may hold pages written in it, which it skips. */
        litryn_publishing_view view;
        TRY(litryn_publishing_get(a->request.document.publishing, &view));
        if (a->request.document.story < view.story_count)
        {
            a->wrapper = view.stories[a->request.document.story].text_body;
        }
        for (size_t t = 0; t < view.sequence_count; ++t)
        {
            if (view.sequences[t].story == a->request.document.story)
            {
                a->flow = t;
                a->pages = view.pages;
                a->page_count = view.page_count;
            }
        }
    }
    /* Without a wrapping \\block the text's own Content takes its footnotes. */
    const assembly_frame root_frame = {.event = {.authored = true,
                                                 .node = selected,
                                                 .parent = SIZE_MAX,
                                                 .value = SIZE_MAX,
                                                 .call = SIZE_MAX,
                                                 .depth = 1},
                                       .footer = !a->wrapper.length};
    return litryn_vector_append(&a->stack, &root_frame, 1);
}

static litryn_result normalize(litryn_content_assembly *a, litryn_result status)
{
    if (!a->allocation_failed &&
        (a->storage_limit || a->report.work.flow.exceeded != LITRYN_FLOW_LIMIT_NONE))
    {
        a->report.outcome = LITRYN_ASSEMBLY_LIMIT;
        a->report.limit =
            a->storage_limit ? LITRYN_FLOW_LIMIT_STORAGE : a->report.work.flow.exceeded;
        return LITRYN_OK;
    }
    return status;
}

litryn_result litryn_content_assembly_create(litryn_allocator allocator,
                                             const litryn_assembly_request *r,
                                             litryn_content_assembly **out)
{
    if (!litryn_allocator_is_valid(allocator) || r == NULL || out == NULL ||
        r->document.source == NULL || r->document.authored == NULL || r->calls == 0 ||
        r->limits.visits == 0 || r->limits.inspected_bytes == 0 || r->limits.records == 0 ||
        r->limits.persistent_empty == 0 || r->limits.logical_bytes == 0 || r->limits.depth == 0 ||
        r->limits.storage_bytes == 0)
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
    litryn_result s = litryn_authored_result_validate_source(
        r->document.authored, 0, r->document.source_id, r->document.source);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (r->limits.storage_bytes < sizeof(litryn_content_assembly))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_content_assembly *a = NULL;
    s = litryn_allocate(allocator, sizeof(*a), _Alignof(litryn_content_assembly), (void **)&a);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *a = (litryn_content_assembly){
        .allocator = allocator,
        .request = *r,
        .live = sizeof(*a),
        .root = litryn_authored_handle_null(),
        .configuration = litryn_authored_handle_null(),
        .report = {.setup = litryn_authored_handle_null(),
                   .second_setup = litryn_authored_handle_null(),
                   .subject = litryn_authored_handle_null(),
                   .call = SIZE_MAX,
                   .parent = SIZE_MAX,
                   .work = {.allocations = 1,
                            .peak_bytes = sizeof(*a),
                            .flow = {.max_visits = r->limits.visits,
                                     .max_bytes = r->limits.inspected_bytes,
                                     .max_records = r->limits.records,
                                     .max_persistent_empty = r->limits.persistent_empty,
                                     .max_logical = r->limits.logical_bytes,
                                     .max_depth = r->limits.depth}}}};
    s = initialize(a);
    s = normalize(a, s);
    if (s != LITRYN_OK)
    {
        litryn_content_assembly_destroy(a);
        return s;
    }
    *out = a;
    return LITRYN_OK;
}

litryn_result litryn_content_assembly_next(litryn_content_assembly *a, litryn_assembly_report *out)
{
    if (a == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a->allocation_failed)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result s =
        a->report.outcome == LITRYN_ASSEMBLY_READY ? normalize(a, walk(a)) : LITRYN_OK;
    if (s == LITRYN_OK)
    {
        *out = a->report;
    }
    return s;
}

bool litryn_content_assembly_paused(const litryn_content_assembly *a)
{
    return a && a->paused;
}

size_t litryn_content_assembly_notes(const litryn_content_assembly *a)
{
    return a ? a->notes.length + a->footnotes.length : 0;
}

size_t litryn_content_assembly_footnotes(const litryn_content_assembly *a)
{
    return a ? a->footnotes.length : 0;
}

bool litryn_content_assembly_footnote(const litryn_content_assembly *a, size_t index,
                                      litryn_authored_handle *node, size_t *child)
{
    if (!a || index >= a->footnotes.length)
    {
        return false;
    }
    const assembly_note *met = &((const assembly_note *)a->footnotes.data)[index];
    *node = met->node;
    *child = met->child;
    return !met->generated;
}

litryn_result litryn_content_assembly_pause_at(litryn_content_assembly *a, size_t pause)
{
    if (!a || !a->request.resume || (a->paused && pause <= a->request.pause))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    a->request.pause = pause;
    a->paused = false;
    return LITRYN_OK;
}

litryn_result litryn_content_assembly_supply(litryn_content_assembly *a,
                                             const litryn_content_value *value, litryn_u64 identity,
                                             const litryn_content_binding *bindings, size_t count)
{
    if (a == NULL || value == NULL || a->report.outcome != LITRYN_ASSEMBLY_NEEDS_CALL ||
        (count && bindings == NULL) || count > SIZE_MAX / sizeof(*bindings))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result s = charge(a, LITRYN_FLOW_LIMIT_VISITS, count);
    if (s != LITRYN_OK)
    {
        return normalize(a, s);
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (bindings[i].source != a->request.document.source ||
            bindings[i].authored != a->request.document.authored)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        s = litryn_content_check_binding(&bindings[i]);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    const size_t previous = a->bindings.length;
    s = litryn_vector_append(&a->bindings, bindings, count);
    if (s == LITRYN_OK && count > 1)
    {
        litryn_content_binding *copy = (litryn_content_binding *)a->bindings.data + previous;
        litryn_content_sort_bindings(copy, count);
        for (size_t i = 1; i < count; ++i)
        {
            if (copy[i - 1].reference.input_ordinal == copy[i].reference.input_ordinal)
            {
                a->bindings.length = previous;
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    if (s == LITRYN_OK)
    {
        assembly_call *c = &((assembly_call *)a->calls.data)[a->report.call];
        c->value.value = value;
        c->value.identity = identity;
        c->value.first_binding = a->bindings.length - count;
        c->value.binding_count = count;
        a->report.outcome = LITRYN_ASSEMBLY_READY;
    }
    return normalize(a, s);
}

void litryn_content_assembly_destroy(litryn_content_assembly *a)
{
    if (a == NULL)
    {
        return;
    }
    litryn_vector_destroy(&a->stack);
    litryn_vector_destroy(&a->events);
    litryn_vector_destroy(&a->calls);
    litryn_vector_destroy(&a->bindings);
    litryn_vector_destroy(&a->slots);
    litryn_vector_destroy(&a->notes);
    litryn_vector_destroy(&a->footnotes);
    litryn_deallocate(a->allocator, a, sizeof(*a), _Alignof(litryn_content_assembly));
}

litryn_result litryn_content_assembly_report(const litryn_content_assembly *a,
                                             litryn_assembly_report *out)
{
    if (a == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = a->report;
    return LITRYN_OK;
}

litryn_result litryn_content_assembly_request(const litryn_content_assembly *a,
                                              litryn_assembly_request *out)
{
    if (a == NULL || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = a->request;
    return LITRYN_OK;
}

size_t litryn_content_assembly_event_count(const litryn_content_assembly *a)
{
    return a == NULL ? 0 : a->events.length;
}

litryn_result litryn_content_assembly_event(const litryn_content_assembly *a, size_t index,
                                            litryn_assembly_event *out)
{
    if (a == NULL || out == NULL || index >= a->events.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const litryn_assembly_event *)a->events.data)[index];
    return LITRYN_OK;
}

litryn_result litryn_content_assembly_call(const litryn_content_assembly *a, size_t index,
                                           litryn_assembly_call *out)
{
    if (a == NULL || out == NULL || index >= a->calls.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const assembly_call *)a->calls.data)[index].value;
    return LITRYN_OK;
}
