#include "content_assembly.h"
#include "authored_reuse.h"
#include "authored_value.h"
#include "command_manifest.h"
#include "command_names.h"
#include "litryn/vector.h"
#include "parser_cursor.h"
#include <stdint.h>
#include <string.h>

typedef struct assembly_frame
{
    litryn_assembly_event event;
    litryn_authored_node_info info;
    litryn_content_node native;
    litryn_authored_handle body;
    /* For \\endnotes, which has no gaps: cursor and end bound the endnotes it collects. */
    size_t next, cursor, end;
    size_t counted;   /* The occurrence the places in its call, or in its note, count from. */
    size_t apart;     /* How many of the occurrences in it no place outside it counts. */
    litryn_u32 entry; /* The file its gaps are in: a composed root holds several files' children. */
    bool entered, gaps, style, call, heading, leaf, endnotes;
    /* It stands in the text where it is written, or a note's body is collected, so what it holds
     * has places there: nothing a call or a \\body shows, nor another file's. */
    bool placed;
    /* It has notes to enter past its children: an \\endnotes, or the text's outermost Content (its
     * wrapping \\block's body, else its own), which takes the text's footnotes. `asked`: its NOTES
     * event is out for the next. */
    bool collects, asked;
    bool lists; /* A \\contents whose ENTRIES event is still to come. */
    /* A \\row (`row`) and its body (`trivia`): the rest of a line after the row's opening brace
     * or a `|` is trivia (LANGUAGE §8, FRONTEND "Table cells"), so its body's gaps are read and
     * checked but make no space and open no paragraph (one would stand at the first cell). */
    bool row, trivia;
    /* A call whose body holds parts, never text (`parts`), and that body and its paragraphs
     * (`code`), where a comment opens anywhere on a line (FRONTEND "Comments and Lua"). */
    bool parts, code;
} assembly_frame;

/* A note met at its mark, entered again after its text (a footnote) or under the \\endnotes that
 * collects it, with the mark's reference fields (a note reached through a forward keeps the
 * forward's), never the text's own, and its name (`made`). A generated note (doc.footnote,
 * doc.endnote) is its call's native node, `value` and `call` its event's, and `mark` its mark's
 * occurrence. */
typedef struct assembly_note
{
    litryn_authored_handle node;
    bool has_reference, generated, again; /* `again`: its event's. */
    size_t reference_call;
    litryn_content_reference reference;
    litryn_content_handle native;
    size_t value, call, mark;
    litryn_semantic_made made;
} assembly_note;

typedef struct assembly_call
{
    litryn_assembly_call value;
    bool active, complete;
} assembly_call;

/* The pages written in a story's text, a paginate's own (LANGUAGE §4 rule 3): the text skips their
 * calls. */
typedef struct written_pages
{
    const litryn_publishing *order;
    const size_t *insertions;
    size_t count;
} written_pages;

struct litryn_content_assembly
{
    litryn_allocator allocator;
    litryn_assembly_request request;
    litryn_assembly_report report;
    litryn_authored_handle root, configuration;
    written_pages pages;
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
    litryn_authored_origin wrapper;
    bool footer; /* What takes them is found. */
    /* Of a part walked by itself: the bodies it begins behind and ends before, where it does. */
    litryn_authored_origin after, upto;
    bool begins, ends;
    /* Read as it goes (litryn_content_assembly_step): the events handed out of those kept, and the
     * next note of a walk going on inside its text, once it was told (`told`). */
    size_t handed;
    litryn_authored_handle note;
    bool told;
    size_t live, preamble_end;
    bool storage_limit, allocation_failed;
};

/* A command's name as the graph spells it, its segments joined by `.`, whole in `name` (empty);
 * false when it has none, the graph is absent or there is no memory to spell it. */
static bool command_name(const litryn_content_document_context *d,
                         const litryn_authored_construct_info *call, litryn_spelling *name,
                         litryn_publishing_view *graph)
{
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

/* Whether a command names a value a \\let declares in the document's graph, or a field of one. */
static bool shared_value_named(const litryn_content_document_context *d, litryn_allocator allocator,
                               const litryn_authored_construct_info *call)
{
    litryn_publishing_view graph;
    litryn_spelling name;
    litryn_spelling_init(&name, allocator);
    bool found = false;
    if (command_name(d, call, &name, &graph))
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

/* Whether a command is a use of an \\artwork the document's graph declares. */
static bool artwork_named(const litryn_content_document_context *d, litryn_allocator allocator,
                          const litryn_authored_construct_info *call)
{
    litryn_publishing_view graph;
    litryn_spelling name;
    litryn_spelling_init(&name, allocator);
    bool found = false;
    if (command_name(d, call, &name, &graph))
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

/* Whether a call is one of a command the document or a library it uses declares, whatever that
 * makes; without a graph evaluation alone can say so. */
static bool declared_named(const litryn_content_document_context *d, litryn_allocator allocator,
                           const litryn_authored_construct_info *call)
{
    litryn_publishing_view graph;
    litryn_command_manifest_entry entry;
    size_t use;
    litryn_spelling name;
    litryn_spelling_init(&name, allocator);
    const bool found =
        !d->publishing ||
        (command_name(d, call, &name, &graph) &&
         litryn_publishing_command_named(d->publishing, NULL, name.bytes, &entry, &use));
    litryn_spelling_destroy(&name);
    return found;
}

/* Whether a call is a visual command's that the graph draws as an unnamed artwork holding its
 * visual (LANGUAGE §5, §8, §9): a picture in text, never a call evaluated here. Found by its
 * spelling's key (litryn_publishing_drawn_key), as typography places it. */
static bool drawn_call(const litryn_content_document_context *d, litryn_allocator allocator,
                       litryn_authored_handle node, const litryn_authored_construct_info *call)
{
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
    litryn_authored_origin o;
    if (!any || litryn_authored_result_whole(d->authored, node, &o) != LITRYN_OK)
    {
        return false;
    }
    litryn_spelling key;
    litryn_spelling_init(&key, allocator);
    const bool drawn = litryn_publishing_drawn_key(allocator, d->authored, &o, d->source_id,
                                                   d->source, &key) == LITRYN_OK;
    bool found = false;
    for (size_t k = 0; drawn && k < graph.owner_count && !found; ++k)
    {
        found = graph.owners[k].called && litryn_publishing_artwork_is(&graph.owners[k], key.bytes);
    }
    litryn_spelling_destroy(&key);
    return found;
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
        const assembly_frame *in = a->stack.length > 1 ? f - 1 : NULL;
        a->report.parent = f->event.parent;
        a->report.within =
            in && in->event.authored ? in->event.node : litryn_authored_handle_null();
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
    c.code = f->code;
    litryn_assembly_place place = !f->placed ? LITRYN_ASSEMBLY_NOWHERE
                                  : occupied ? LITRYN_ASSEMBLY_GAP
                                             : LITRYN_ASSEMBLY_LINE;
    while (c.position < end)
    {
        TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, 1));
        const size_t start = c.position;
        const int byte = litryn_parser_peek(&c, 0);
        litryn_assembly_event e = f->event;
        e.parent = f->event.occurrence;
        e.kind = LITRYN_ASSEMBLY_SPACE;
        e.place = place;
        e.at = f->cursor;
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
                place = LITRYN_ASSEMBLY_NOWHERE;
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
static bool text_body(const litryn_content_document_context *d, litryn_authored_handle node,
                      litryn_authored_handle *shown)
{
    bool is = false;
    return d->publishing &&
           litryn_publishing_text_body(d->publishing, d->source, d->source_id, d->authored,
                                       d->story, node, &is, shown) == LITRYN_OK &&
           is;
}

/* Whether a call is a string input's name in this text, an artwork frame's
 * (litryn_publishing_text_input). */
static bool text_input(const litryn_content_document_context *d, litryn_authored_handle node)
{
    bool is = false;
    const char *shown = NULL;
    return d->publishing &&
           litryn_publishing_text_input(d->publishing, d->source, d->source_id, d->authored,
                                        d->story, node, &is, &shown) == LITRYN_OK &&
           is;
}

const litryn_content_stand_in *
litryn_content_stand_in_of(const litryn_content_document_context *document,
                           litryn_authored_handle node)
{
    size_t lo = 0;
    size_t hi = document->stand_ins ? document->stand_ins->count : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_content_stand_in *x = &document->stand_ins->items[mid];
        if (x->call.index == node.index)
        {
            return x;
        }
        lo = x->call.index < node.index ? mid + 1 : lo;
        hi = x->call.index < node.index ? hi : mid;
    }
    return NULL;
}

/* What a construct met in text is to the walk: a core construct, or, of no core form, what the
 * document's graph has under its name. */
typedef enum construct_form
{
    CONSTRUCT_CORE,
    CONSTRUCT_COMMAND, /* A command's call, or one to no command: evaluation answers it. */
    CONSTRUCT_LEAF,    /* A value's, an artwork's or a string input's name: typography sets it. */
    CONSTRUCT_DRAWN,   /* A visual command's call in text or as a figure's picture (LANGUAGE §9):
                        * the graph draws its visual; typography places it as an artwork's use. */
    CONSTRUCT_BODY     /* `\\body` in an artwork frame's text (LANGUAGE §3). */
} construct_form;

static construct_form form_of(const litryn_content_document_context *d, litryn_allocator allocator,
                              litryn_authored_handle node,
                              const litryn_authored_construct_info *call,
                              litryn_authored_handle *shown)
{
    if (call->core_form != LITRYN_AUTHORED_CORE_NONE)
    {
        return CONSTRUCT_CORE;
    }
    if (text_input(d, node) || shared_value_named(d, allocator, call) ||
        artwork_named(d, allocator, call))
    {
        return CONSTRUCT_LEAF;
    }
    return drawn_call(d, allocator, node, call) ? CONSTRUCT_DRAWN
           : text_body(d, node, shown)          ? CONSTRUCT_BODY
                                                : CONSTRUCT_COMMAND;
}

/* Whether a node met in text is a problem that stands as its bytes (LANGUAGE "Problems and their
 * stand-ins"), as it is written or by the document's `stand_ins`. A command's call that does not
 * close is one too, but first a call to no command where none has its name. */
static bool stands_as_bytes(const litryn_content_document_context *document,
                            litryn_authored_handle node, litryn_authored_node_info info,
                            construct_form form, const litryn_authored_construct_info *call)
{
    return litryn_authored_stands_as_bytes(document->authored, node, &info,
                                           form == CONSTRUCT_COMMAND ? NULL : call) ||
           litryn_content_stand_in_of(document, node) != NULL;
}

/* What a node met in text is to the walk, `call` where it is a construct's. */
static litryn_result met(const litryn_content_document_context *d, litryn_allocator allocator,
                         litryn_authored_handle node, litryn_authored_node_info *info,
                         litryn_authored_construct_info *call, construct_form *form)
{
    litryn_authored_handle shown;
    *call = (litryn_authored_construct_info){0};
    *form = CONSTRUCT_CORE;
    litryn_result s = litryn_authored_result_node(d->authored, node, info);
    if (s == LITRYN_OK && info->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        s = litryn_authored_result_construct(d->authored, node, call);
        *form = s == LITRYN_OK ? form_of(d, allocator, node, call, &shown) : *form;
    }
    return s;
}

litryn_result litryn_content_is_problem(const void *document, litryn_allocator allocator,
                                        litryn_authored_handle node, bool *out)
{
    const litryn_content_document_context *d = document;
    litryn_authored_node_info info;
    litryn_authored_construct_info call;
    construct_form form;
    const litryn_result s = met(d, allocator, node, &info, &call, &form);
    *out = s == LITRYN_OK &&
           (stands_as_bytes(d, node, info, form, &call) ||
            (form == CONSTRUCT_COMMAND && (!call.closes || !declared_named(d, allocator, &call))));
    return s;
}

litryn_result litryn_content_is_call(const litryn_content_document_context *document,
                                     litryn_allocator allocator, litryn_authored_handle node,
                                     bool *out)
{
    litryn_authored_node_info info;
    litryn_authored_construct_info call;
    construct_form form;
    const litryn_result s = met(document, allocator, node, &info, &call, &form);
    *out = s == LITRYN_OK && form == CONSTRUCT_COMMAND &&
           !stands_as_bytes(document, node, info, form, &call);
    return s;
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

/* What names the next occurrence where `f` stands in what a call made; a null call elsewhere. */
static litryn_semantic_made next_name(const litryn_content_assembly *a, const assembly_frame *f)
{
    litryn_semantic_made made = f->event.made;
    made.place = litryn_authored_handle_is_valid(made.call)
                     ? (litryn_u32)(a->report.work.occurrences - f->counted)
                     : 0;
    return made;
}

/* Names a node about to be the next occurrence: a call standing in the text itself names what it
 * makes, and in a note's body the places count from the body. (An artwork's text may show the text
 * of its use twice, its calls named alike in both: nothing there is found by a name.) */
static litryn_result take_name(litryn_content_assembly *a, assembly_frame *f)
{
    const bool names = f->call && !litryn_authored_handle_is_valid(f->event.made.call);
    f->event.made.call = names ? f->event.node : f->event.made.call;
    f->counted = names || f->event.collected ? a->report.work.occurrences : f->counted;
    f->event.made = next_name(a, f);
    return litryn_authored_handle_is_valid(f->event.made.call) &&
                   a->report.work.occurrences - f->counted > UINT32_MAX
               ? LITRYN_ERROR_OVERFLOW
               : LITRYN_OK;
}

/* Whether the body of a core command's call holds parts (litryn_command_holds_parts). */
static bool holds_parts(litryn_authored_core_form core)
{
#define PARTS(name, flow, syntax, role) \
    if (core == LITRYN_AUTHORED_CORE_##role) \
    { \
        return litryn_command_holds_parts((const unsigned char *)(name), sizeof(name) - 1); \
    }
    LITRYN_COMMAND_CATALOG(PARTS)
#undef PARTS
    return false;
}

/* Where a note met waits for its body to be entered: an endnote for an \\endnotes, any other, and
 * every one of a node walked by itself, for the end of the walk. */
static litryn_vector *waiting(litryn_content_assembly *a, bool footnote)
{
    return footnote || a->request.alone ? &a->footnotes : &a->notes;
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
        litryn_authored_construct_info call = {0};
        construct_form form = CONSTRUCT_CORE;
        litryn_authored_handle shown = litryn_authored_handle_null();
        if (kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            TRY(litryn_authored_result_construct(authored, f->event.node, &call));
            form = form_of(&a->request.document, a->allocator, f->event.node, &call, &shown);
        }
        const bool problem =
            stands_as_bytes(&a->request.document, f->event.node, f->info, form, &call);
        if (problem || form == CONSTRUCT_COMMAND)
        {
            /* Asked for: evaluation answers a command's call with what it makes, and a problem
             * with its stand-in, nothing inside it read as text. */
            TRY(call_index(a, f->event.node, f->event.call, &f->event.call));
            assembly_call *record = &((assembly_call *)a->calls.data)[f->event.call];
            if (record->active)
            {
                return refuse(a, LITRYN_ASSEMBLY_CYCLE, f->event.node);
            }
            if (record->value.value == NULL)
            {
                a->report.problem = problem;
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
                f->parts = holds_parts(call.core_form);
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
                if (!call.has_name || f->info.flags || f->info.child_count || f->info.entry_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
            }
            else if (litryn_authored_core_note(call.core_form) && f->event.collected)
            {
                /* Collected by \\endnotes: its body, laid out after its number. */
                if (!call.has_name || f->info.child_count)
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
            else if (litryn_authored_core_note(call.core_form))
            {
                /* Its mark, a generated leaf; an endnote's body waits for an \\endnotes. */
                if (!call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                const bool footnote = call.core_form == LITRYN_AUTHORED_CORE_FOOTNOTE;
                const assembly_note met = {.node = f->event.node,
                                           .has_reference = f->event.has_reference,
                                           .reference_call = f->event.reference_call,
                                           .reference = f->event.reference,
                                           .again = f->event.again,
                                           .made = next_name(a, f)};
                TRY(litryn_vector_append(waiting(a, footnote), &met, 1));
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (call.core_form == LITRYN_AUTHORED_CORE_ENDNOTES)
            {
                /* Each endnote met since the last \\endnotes, in order (LANGUAGE §8). */
                if (!call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->endnotes = f->style = f->collects = true;
                f->cursor = a->collected;
                f->end = a->notes.length;
                a->collected = f->end;
                f->body = litryn_authored_handle_null();
            }
            else if (form == CONSTRUCT_LEAF || call.core_form == LITRYN_AUTHORED_CORE_REF ||
                     call.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
                     call.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
                     call.core_form == LITRYN_AUTHORED_CORE_TODAY ||
                     call.core_form == LITRYN_AUTHORED_CORE_CONTENTS ||
                     call.core_form == LITRYN_AUTHORED_CORE_FIGURE_VISUAL ||
                     call.core_form == LITRYN_AUTHORED_CORE_ANCHORED ||
                     call.core_form == LITRYN_AUTHORED_CORE_EQUATION ||
                     call.core_form == LITRYN_AUTHORED_CORE_BREAK)
            {
                /* A leaf, its text or object typography's: no call, no Content. A figure's
                 * picture is one too: its figure reads it, and its body is never text; a
                 * \\break holds none, typography reads its kind. */
                if (!call.has_name || f->info.child_count)
                {
                    return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, f->event.node);
                }
                f->style = true;
                f->leaf = true;
                f->lists = call.core_form == LITRYN_AUTHORED_CORE_CONTENTS;
                f->body = litryn_authored_handle_null();
            }
            else if (form == CONSTRUCT_DRAWN)
            {
                /* Its arguments, a body among them, are its Lua's, never text. */
                f->style = true;
                f->leaf = true;
                f->body = litryn_authored_handle_null();
            }
            else if (form == CONSTRUCT_BODY)
            {
                /* `\\body` in an artwork frame's text (LANGUAGE §3): a scope that changes
                 * nothing, whose body is the use's; nothing for a use without one. */
                f->style = true;
                f->leaf = !litryn_authored_handle_is_valid(shown);
                f->placed = false;
                f->body = shown;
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
        if (!f->call && !f->style && !litryn_command_outer_valid(f->info, true) &&
            !litryn_authored_container(kind))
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
            if (a->stack.length == 1)
            {
                f->event.place = LITRYN_ASSEMBLY_GAP; /* After what opens it. */
                f->event.at = f->cursor;
            }
        }
        if (kind == LITRYN_AUTHORED_CONTENT && !a->footer && !f->event.collected)
        {
            /* Without a wrapping \\block the text's own Content takes its footnotes. */
            litryn_authored_origin o = {0};
            TRY(a->wrapper.length ? whole(a, f->event.node, &o) : LITRYN_OK);
            a->footer = f->collects = !a->wrapper.length || (o.start == a->wrapper.start &&
                                                             o.length == a->wrapper.length);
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
                                       .reference = f->event.reference,
                                       .made = next_name(a, f)};
            TRY(litryn_vector_append(waiting(a, f->native.kind == LITRYN_CONTENT_FOOTNOTE), &met,
                                     1));
            f->leaf = true;
        }
        else if (f->native.kind == LITRYN_CONTENT_ENDNOTES)
        {
            /* doc.endnotes, as \\endnotes: each endnote met since the last one, in order. */
            f->endnotes = f->collects = true;
            f->cursor = a->collected;
            f->end = a->notes.length;
            a->collected = f->end;
        }
    }
    TRY(take_name(a, f));
    f->event.occurrence = a->report.work.occurrences++;
    TRY(emit(a, f->event));
    f->entered = true;
    return LITRYN_OK;
}

/* A met note's second ENTER: its body, authored or generated, with its mark's reference fields. */
static void note_event(const assembly_note *met, litryn_assembly_event *event)
{
    event->made = (litryn_semantic_made){.call = met->made.call, .mark = met->made.place};
    event->collected = true;
    event->again = met->again;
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

static litryn_result pages_written(const litryn_content_document_context *d, bool written,
                                   written_pages *out)
{
    *out = (written_pages){0};
    if (!d->publishing)
    {
        return LITRYN_OK;
    }
    litryn_publishing_view view;
    const litryn_result r = litryn_publishing_get(d->publishing, &view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_publishing_story *story =
        written ? (d->story < view.written_story_count ? view.stories + d->story : NULL)
                : litryn_publishing_story_at(d->publishing, d->story).definition;
    if (!story)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (story->sequence >= view.sequence_count)
    {
        return LITRYN_OK;
    }
    const litryn_publishing_sequence *flow = view.sequences + story->sequence;
    if (flow->insertion_count)
    {
        *out = (written_pages){.order = view.order,
                               .insertions = view.insertions + flow->first_insertion,
                               .count = flow->insertion_count};
    }
    return LITRYN_OK;
}

/* Whether `node` is the call of one of those pages, or a paragraph holding only one: either is
 * skipped, and a paragraph around one continues after it. */
static litryn_result written_page(const litryn_authored_result *authored,
                                  const written_pages *pages, litryn_authored_handle node,
                                  bool *out)
{
    *out = false;
    if (!pages->count)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    litryn_authored_handle call = node;
    litryn_result s = litryn_authored_result_node(authored, node, &n);
    if (s == LITRYN_OK && n.kind == LITRYN_AUTHORED_PARAGRAPH && n.child_count == 1)
    {
        s = litryn_authored_result_child(authored, node, 0, &call);
        s = s == LITRYN_OK ? litryn_authored_result_node(authored, call, &n) : s;
    }
    const bool invoked = s == LITRYN_OK && n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
    for (size_t p = 0; invoked && p < pages->count && !*out; ++p)
    {
        *out = litryn_authored_handle_equal(
            litryn_publishing_page_definition_at(pages->order, pages->insertions[p])->call, call);
    }
    return s;
}

litryn_result litryn_content_assembly_skips(const litryn_content_document_context *document,
                                            litryn_authored_handle node, bool *out)
{
    written_pages pages;
    const litryn_result s = pages_written(document, false, &pages);
    return s == LITRYN_OK ? written_page(document->authored, &pages, node, out) : s;
}

/* How many nodes a body has to enter, notes aside. */
static size_t children_of(const assembly_frame *f)
{
    return f->leaf || f->endnotes                      ? 0
           : f->call || f->style                       ? 1
           : f->event.authored                         ? f->info.child_count
           : f->native.kind == LITRYN_CONTENT_AUTHORED ? 1
           /* Generated maths holds its notation, and a figure's picture its spelling, no text of
            * the flow. */
           : f->native.kind == LITRYN_CONTENT_MATH || f->native.kind == LITRYN_CONTENT_EQUATION ||
                   f->native.kind == LITRYN_CONTENT_VISUAL
               ? 0
               : f->native.child_count;
}

/* The next node a body enters, of its own reference fields. */
static assembly_frame inside(const assembly_frame *f)
{
    return (assembly_frame){.placed = f->placed && f->event.authored && !f->call,
                            .counted = f->counted,
                            .trivia = f->row,
                            .code = f->style ? f->parts : f->code,
                            .event = {.kind = LITRYN_ASSEMBLY_ENTER,
                                      .made = f->event.made,
                                      .node = litryn_authored_handle_null(),
                                      .parent = f->event.occurrence,
                                      .edge = f->next,
                                      .depth = f->event.depth + 1,
                                      .value = f->event.value,
                                      .call = f->event.call,
                                      .has_reference = f->event.has_reference,
                                      .reference_call = f->event.reference_call,
                                      .reference = f->event.reference}};
}

/* The body of a note `f` collects, entered under it. */
static assembly_frame under(const assembly_frame *f, const assembly_note *met)
{
    assembly_frame note = inside(f);
    const litryn_assembly_event here = note.event;
    note.placed = note.placed && !met->generated && !met->has_reference;
    note_event(met, &note.event);
    if (f->endnotes)
    {
        /* With the \\endnotes' reference fields, where its body is. */
        note.event.has_reference = here.has_reference;
        note.event.reference_call = here.reference_call;
        note.event.reference = here.reference;
    }
    return note;
}

/* The next note a body collects entered again under it: never under its mark's paragraph; laid out
 * after its number, a footnote's at the foot of its reference's column. False past the last. */
static litryn_result collect(litryn_content_assembly *a, assembly_frame *f, bool *more)
{
    assembly_note met = {.node = a->note, .made = litryn_semantic_unmade()};
    if (a->request.open_count)
    {
        if (!a->told)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *more = litryn_authored_handle_is_valid(met.node);
    }
    else
    {
        const assembly_note *notes = f->endnotes ? a->notes.data : a->footnotes.data;
        size_t *next = f->endnotes ? &f->cursor : &a->footnoted;
        *more = *next < (f->endnotes ? f->end : a->footnotes.length);
        met = *more ? notes[(*next)++] : met;
    }
    const assembly_frame note = under(f, &met);
    return *more ? litryn_vector_append(&a->stack, &note, 1) : LITRYN_OK;
}

/* A node a walk begins with: a text, a part walked by itself, or the body of a note met in one, as
 * the text's own Content enters them. */
static assembly_frame lone(litryn_authored_handle node)
{
    return (assembly_frame){.event = {.authored = true,
                                      .node = node,
                                      .made = litryn_semantic_unmade(),
                                      .parent = SIZE_MAX,
                                      .value = SIZE_MAX,
                                      .call = SIZE_MAX,
                                      .depth = 2}};
}

/* Past a part walked by itself, or a note's body after it: the next note's. */
static litryn_result noted(litryn_content_assembly *a)
{
    if (a->footnoted == a->footnotes.length)
    {
        return LITRYN_OK;
    }
    assembly_frame note = lone(litryn_authored_handle_null());
    note_event((const assembly_note *)a->footnotes.data + a->footnoted++, &note.event);
    return litryn_vector_append(&a->stack, &note, 1);
}

/* The places of what is made after `f` in the calls it stands in count it as one, and nothing in
 * it: the bodies an \\endnotes collected were made where their marks stand, and a call that stands
 * as its bytes is one thing, as the picture is that the graph draws for one spelled alike. */
static void counted_as_one(litryn_content_assembly *a, const assembly_frame *f)
{
    const size_t held = a->report.work.occurrences - f->event.occurrence - 1 - f->apart;
    assembly_frame *open = a->stack.data;
    for (size_t k = 0; k < a->stack.length; ++k)
    {
        open[k].counted += held;
        open[k].apart += held;
    }
}

/* Past a body's last child: the gap there, the notes it collects or the entries it lists, its
 * end. */
static litryn_result leave(litryn_content_assembly *a, assembly_frame *f)
{
    if (f->lists)
    {
        litryn_assembly_event e = f->event;
        litryn_authored_origin o = {0};
        TRY(whole(a, f->event.node, &o));
        e.kind = LITRYN_ASSEMBLY_ENTRIES;
        e.parent = f->event.occurrence;
        e.place = f->placed ? LITRYN_ASSEMBLY_ENTRY : LITRYN_ASSEMBLY_NOWHERE;
        e.at = o.start + o.length;
        f->lists = false;
        return emit(a, e);
    }
    if (f->gaps && f->cursor < f->end)
    {
        TRY(gap(a, f, f->end));
        f->cursor = f->end;
    }
    if (f->collects && !f->asked)
    {
        litryn_assembly_event e = f->event;
        e.kind = LITRYN_ASSEMBLY_NOTES;
        e.parent = f->event.occurrence;
        e.endnotes = f->endnotes;
        e.place = LITRYN_ASSEMBLY_NOWHERE;
        if (f->event.authored)
        {
            litryn_authored_origin o = {.source_entry = f->entry, .start = f->end};
            TRY(f->endnotes ? whole(a, f->event.node, &o) : LITRYN_OK);
            e.place = f->placed ? LITRYN_ASSEMBLY_NOTE : LITRYN_ASSEMBLY_NOWHERE;
            e.at = o.start + o.length;
        }
        f->asked = true;
        a->told = false;
        return emit(a, e);
    }
    if (f->collects)
    {
        bool more = false;
        f->asked = false;
        TRY(collect(a, f, &more));
        if (more)
        {
            return LITRYN_OK;
        }
        f->collects = false;
        if (f->endnotes)
        {
            counted_as_one(a, f);
        }
    }
    if (f->call)
    {
        assembly_call *c = &((assembly_call *)a->calls.data)[f->event.call];
        c->active = false;
        c->complete = true;
        if (c->value.problem)
        {
            counted_as_one(a, f);
        }
    }
    if ((!f->event.authored && f->native.kind == LITRYN_CONTENT_HEADING) || f->heading)
    {
        litryn_assembly_event end = f->event;
        end.kind = LITRYN_ASSEMBLY_HEADING_END;
        end.place = LITRYN_ASSEMBLY_NOWHERE;
        TRY(emit(a, end));
    }
    --a->stack.length;
    return a->request.alone && !a->stack.length ? noted(a) : LITRYN_OK;
}

/* How a node stands to the part of a text walked by itself. */
typedef enum part_side
{
    PART_BEFORE, /* The part begins behind it, or it is what that begins behind. */
    PART_ROUND,  /* It holds what the part begins behind. */
    PART_WITHIN,
    PART_PAST /* The part ends before it. */
} part_side;

static litryn_result part_side_of(litryn_content_assembly *a, litryn_authored_handle node,
                                  part_side *side, size_t *end)
{
    litryn_authored_origin o = {0};
    *side = PART_WITHIN;
    TRY(a->begins || a->ends ? whole(a, node, &o) : LITRYN_OK);
    *end = o.start + o.length;
    if (a->begins && o.source_entry == a->after.source_entry && o.start <= a->after.start)
    {
        *side = *end > a->after.start + a->after.length ? PART_ROUND : PART_BEFORE;
    }
    else if (a->ends && o.source_entry == a->upto.source_entry && o.start >= a->upto.start)
    {
        *side = PART_PAST;
    }
    return LITRYN_OK;
}

/* The walk's next step: a node entered, the gap before a body's next child, or past its last. */
static litryn_result advance(litryn_content_assembly *a)
{
    assembly_frame *f = &((assembly_frame *)a->stack.data)[a->stack.length - 1];
    if (!f->entered)
    {
        return enter(a, f);
    }
    if (f->event.depth == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (f->next == children_of(f))
    {
        return leave(a, f);
    }
    assembly_frame next = inside(f);
    if (f->call)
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
        }
        else
        {
            TRY(litryn_authored_result_child(a->request.document.authored, f->event.node, f->next,
                                             &next.event.node));
        }
        part_side side;
        size_t end;
        TRY(part_side_of(a, next.event.node, &side, &end));
        next.event.again = side == PART_ROUND;
        if (side == PART_BEFORE)
        {
            f->cursor = f->gaps ? end : f->cursor;
            ++f->next;
            return LITRYN_OK;
        }
        if (side == PART_PAST)
        {
            /* In what the part holds of its own, or in the last of its notes. */
            a->stack.length = 0;
            return noted(a);
        }
        if (f->gaps)
        {
            litryn_authored_origin o = {0};
            TRY(whole(a, next.event.node, &o));
            /* An included file's root child: no gap of the main file lies before it. */
            next.placed = next.placed && o.source_entry == f->entry;
            if (o.source_entry == f->entry)
            {
                TRY(gap(a, f, o.start));
                if (o.length > f->end - o.start)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                f->cursor = o.start + o.length;
                next.event.place = f->placed ? LITRYN_ASSEMBLY_CHILD : LITRYN_ASSEMBLY_NOWHERE;
                next.event.at = o.start;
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
            return LITRYN_OK;
        }
        /* A page written inside a paginate's text is placed among its pages, not in its text
         * (LANGUAGE §4 rule 3). */
        bool page = false;
        TRY(written_page(a->request.document.authored, &a->pages, next.event.node, &page));
        if (page)
        {
            ++f->next;
            return LITRYN_OK;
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
            TRY(litryn_content_child(c->value.value, f->event.native, f->next, &next.event.native));
        }
    }
    ++f->next;
    return litryn_vector_append(&a->stack, &next, 1);
}

static litryn_result walk(litryn_content_assembly *a)
{
    while (a->stack.length)
    {
        TRY(advance(a));
    }
    a->report.outcome = LITRYN_ASSEMBLY_COMPLETE;
    return LITRYN_OK;
}

/* Where a body open round another where a walk goes on is read on from: past `inner`, one of its
 * children. False where it is none. */
static litryn_result past_child(litryn_content_assembly *a, assembly_frame *f,
                                litryn_authored_handle inner, bool *is)
{
    const litryn_authored_result *authored = a->request.document.authored;
    litryn_authored_node_info info;
    litryn_authored_handle child = f->body;
    *is = f->style && !f->leaf && !f->endnotes;
    if (f->gaps && litryn_authored_result_node(authored, inner, &info) == LITRYN_OK)
    {
        litryn_authored_origin o = {0};
        TRY(whole(a, inner, &o));
        TRY(litryn_authored_reuse_child_at(authored, f->event.node, o.start, &f->next, &child));
        *is = o.source_entry == f->entry;
        f->cursor = o.start + o.length;
    }
    *is = *is && litryn_authored_handle_equal(child, inner);
    ++f->next;
    return LITRYN_OK;
}

/* A body open where a walk goes on is read on from past all it holds but the notes it collects.
 * False where it collects none. */
static bool to_notes(assembly_frame *f)
{
    f->next = children_of(f);
    f->cursor = f->end;
    return f->collects;
}

/* The bodies open where a walk goes on, each entered again without its event, past what stands
 * before that place; refused where the text is not open so. */
static litryn_result reopen(litryn_content_assembly *a)
{
    const litryn_assembly_request *r = &a->request;
    for (size_t k = 0; k < r->open_count; ++k)
    {
        assembly_frame *f = &((assembly_frame *)a->stack.data)[k];
        bool open = litryn_authored_handle_equal(f->event.node, r->open[k].node);
        TRY(open ? enter(a, f) : LITRYN_OK);
        litryn_vector_clear(&a->events);
        f->event.occurrence = r->open[k].occurrence;
        if (open && k + 1 < r->open_count)
        {
            const litryn_assembly_level *inner = &r->open[k + 1];
            assembly_frame next = inside(f);
            next.event.authored = true;
            next.event.node = inner->node;
            if (inner->collected)
            {
                const assembly_note met = {.node = inner->node, .made = litryn_semantic_unmade()};
                open = to_notes(f);
                next = under(f, &met);
            }
            else
            {
                TRY(past_child(a, f, next.event.node, &open));
                next.event.edge = f->next - 1;
            }
            TRY(open ? litryn_vector_append(&a->stack, &next, 1) : LITRYN_OK);
        }
        else if (open && r->place == LITRYN_ASSEMBLY_ENTRY)
        {
            open = f->lists;
        }
        else if (open && r->place == LITRYN_ASSEMBLY_NOTE)
        {
            open = to_notes(f);
        }
        else if (open)
        {
            const litryn_authored_result *authored = r->document.authored;
            litryn_authored_handle child = f->event.node;
            open = f->gaps && r->at >= f->cursor && r->at <= f->end;
            f->cursor = r->at;
            TRY(!open ? LITRYN_OK
                : r->place == LITRYN_ASSEMBLY_CHILD
                    ? litryn_authored_reuse_child_at(authored, f->event.node, r->at, &f->next,
                                                     &child)
                    : litryn_authored_reuse_children_before(authored, f->event.node, r->at,
                                                            &f->next));
            open = open && litryn_authored_handle_is_valid(child);
        }
        if (!open)
        {
            return refuse(a, LITRYN_ASSEMBLY_UNSUPPORTED, r->open[k].node);
        }
    }
    a->report.work.occurrences = r->occurrence;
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
    if (!a->request.open_count && !a->request.alone)
    {
        /* A walk of the whole text says what the document sets up. */
        litryn_authored_node_info root;
        TRY(litryn_authored_result_node(authored, a->root, &root));
        TRY(charge(a, LITRYN_FLOW_LIMIT_VISITS, root.child_count));
        a->report.work.root_children = root.child_count;
        TRY(litryn_publishing_setup(a->request.document.publishing, authored, &a->report.setup,
                                    &a->report.second_setup));
        if (litryn_authored_handle_is_valid(a->report.setup))
        {
            TRY(whole(a, a->report.setup, &a->report.setup_origin));
        }
        if (litryn_authored_handle_is_valid(a->report.second_setup))
        {
            TRY(whole(a, a->report.second_setup, &a->report.second_setup_origin));
            return refuse(a, LITRYN_ASSEMBLY_MULTIPLE_SETUP, a->report.second_setup);
        }
    }
    litryn_authored_handle selected = a->root;
    const litryn_content_document_context *d = &a->request.document;
    if (d->publishing && a->request.alone)
    {
        TRY(litryn_publishing_check_source(d->publishing, d->source, d->source_id, d->authored));
        TRY(pages_written(d, true, &a->pages));
        /* The item's ordinal is for the semantic index. No placement can
         * supply a body or string input on this walk. */
        a->request.document.story = SIZE_MAX;
    }
    else if (d->publishing)
    {
        TRY(litryn_publishing_bind(d->publishing, d->source, d->source_id, authored, d->story,
                                   &selected));
        a->wrapper = litryn_publishing_story_at(d->publishing, d->story).definition->text_body;
        TRY(pages_written(d, false, &a->pages));
    }
    const litryn_assembly_part *const alone = a->request.alone;
    assembly_frame root_frame = lone(alone ? alone->node : selected);
    a->footer = alone != NULL;
    a->begins = alone && litryn_authored_handle_is_valid(alone->after);
    a->ends = alone && litryn_authored_handle_is_valid(alone->upto);
    TRY(a->begins ? whole(a, alone->after, &a->after) : LITRYN_OK);
    TRY(a->ends ? whole(a, alone->upto, &a->upto) : LITRYN_OK);
    root_frame.event.again = a->begins;
    root_frame.placed = !a->request.alone;
    root_frame.event.depth -= !a->request.alone;
    TRY(litryn_vector_append(&a->stack, &root_frame, 1));
    return reopen(a);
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
        .note = litryn_authored_handle_null(),
        .report = {.setup = litryn_authored_handle_null(),
                   .second_setup = litryn_authored_handle_null(),
                   .subject = litryn_authored_handle_null(),
                   .within = litryn_authored_handle_null(),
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

litryn_result litryn_content_assembly_step(litryn_content_assembly *a, litryn_assembly_event *out,
                                           bool *more)
{
    if (a == NULL || out == NULL || more == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a->allocation_failed)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    if (a->handed == a->events.length)
    {
        litryn_vector_clear(&a->events);
        a->handed = 0;
    }
    while (!a->events.length && a->stack.length && a->report.outcome == LITRYN_ASSEMBLY_READY)
    {
        const litryn_result s = normalize(a, advance(a));
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    if (!a->stack.length && a->report.outcome == LITRYN_ASSEMBLY_READY)
    {
        a->report.outcome = LITRYN_ASSEMBLY_COMPLETE;
    }
    *more = a->handed < a->events.length;
    if (*more)
    {
        *out = ((const litryn_assembly_event *)a->events.data)[a->handed++];
    }
    return LITRYN_OK;
}

litryn_result litryn_content_assembly_note(litryn_content_assembly *a, litryn_authored_handle node)
{
    if (a == NULL || !a->request.open_count || a->told)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    a->note = node;
    a->told = true;
    return LITRYN_OK;
}

/* Whether an origin lies in the document or, in a file it includes (LANGUAGE §7), in that. */
static bool written(const litryn_content_assembly *a, litryn_authored_origin o)
{
    return o.source_entry ? litryn_authored_result_origin_fits(a->request.document.authored, &o)
                          : o.start <= a->request.source_length &&
                                o.length <= a->request.source_length - o.start;
}

/* Whether what a call's value says of it is so of the call asked for: which one it is, where it is
 * written, and in what the command it calls was made. */
static bool asked(const litryn_content_assembly *a, const litryn_content_generator *g)
{
    const litryn_content_command *x = g->command;
    const litryn_assembly_request *r = &a->request;
    if (!x || !x->definition.name || x->identity != (litryn_u64)a->report.call + 1 ||
        !litryn_authored_handle_equal(x->invocation, a->report.subject) || !written(a, x->whole) ||
        !written(a, x->name) || !written(a, x->header))
    {
        return false;
    }
    return g->library_call
               ? g->call_source_id.value == r->document.source_id.value &&
                     g->call_revision == r->revision && g->call_source_length == r->source_length
               : g->source_id.value == r->document.source_id.value && g->revision == r->revision &&
                     g->source_length == r->source_length && written(a, g->whole) &&
                     written(a, g->payload);
}

/* Whether `inputs` are what the call asked for read, from the document: a stand-in read none. */
static litryn_result inputs_asked(const litryn_content_assembly *a,
                                  const litryn_assembly_answer *in, bool lua, bool *so)
{
    *so = !in->inputs && !lua;
    if (!in->inputs || in->problem)
    {
        return LITRYN_OK;
    }
    litryn_command_association of;
    litryn_result s = litryn_command_binding_association(in->inputs, &of);
    *so = s == LITRYN_OK && of.source_id.value == a->request.document.source_id.value &&
          of.revision == a->request.revision && of.source_length == a->request.source_length &&
          of.identity == (litryn_u64)a->report.call + 1 &&
          litryn_authored_handle_equal(of.invocation, a->report.subject);
    for (size_t k = 0; *so && k < litryn_command_binding_count(in->inputs); ++k)
    {
        litryn_command_field field;
        litryn_command_input input;
        s = litryn_command_binding_input(in->inputs, k, &field, &input);
        *so = s == LITRYN_OK &&
              (!input.has_supplier || (written(a, input.origin) && written(a, input.value_origin)));
    }
    return s;
}

litryn_result litryn_content_assembly_supply(litryn_content_assembly *a,
                                             const litryn_assembly_answer *in)
{
    if (a == NULL || in == NULL || in->value == NULL ||
        a->report.outcome != LITRYN_ASSEMBLY_NEEDS_CALL ||
        (in->binding_count && in->bindings == NULL) ||
        in->binding_count > SIZE_MAX / sizeof(*in->bindings))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_content_binding *bindings = in->bindings;
    const size_t count = in->binding_count;
    litryn_content_node root;
    bool so = false;
    litryn_result s = litryn_content_inspect(in->value, litryn_content_root(in->value), &root);
    s = s == LITRYN_OK ? inputs_asked(a, in, root.generator.lua, &so) : s;
    if (s != LITRYN_OK || !so || !asked(a, &root.generator))
    {
        return s == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : s;
    }
    s = charge(a, LITRYN_FLOW_LIMIT_VISITS, count);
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
        c->value.value = in->value;
        c->value.inputs = in->inputs;
        c->value.problem = in->problem;
        c->value.found = in->issue != NULL;
        c->value.issue = in->issue ? *in->issue : (litryn_content_issue){0};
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
