#include "authored_reuse.h"
#include "held_text.h"
#include "language_service.h"
#include "language_syntax.h"
#include "semantic_index.h"
#include "syntax_internal.h"
#include <stdlib.h>
#include <string.h>

/* What stands in a file's outline: a declaration, a named object of a page or an artwork, and in
 * the text a heading with what stands under it, a figure and a table. */
typedef struct symbol
{
    size_t start, end;           /* The bytes it holds: a heading's, up to the next one as high. */
    litryn_language_bytes named; /* The bytes chosen when it is. */
    const char *name, *detail;   /* Held. */
    const char *command;         /* Static. */
    unsigned kind;               /* The protocol's SymbolKind. */
    size_t level;                /* A heading's; zero for any other. */
    size_t body;                 /* Where the body it stands in ends; SIZE_MAX in none. */
} symbol;

typedef struct outline
{
    const litryn_language_view *view;
    litryn_vector symbols;  /* symbol, in the order of the file, what holds others before them. */
    litryn_vector headings; /* size_t: the symbols of those that hold the place reached. */
    litryn_held_text texts;
} outline;

enum
{
    SYMBOL_FILE = 1,
    SYMBOL_MODULE = 2,
    SYMBOL_NAMESPACE = 3,
    SYMBOL_PACKAGE = 4,
    SYMBOL_CLASS = 5,
    SYMBOL_FIELD = 8,
    SYMBOL_FUNCTION = 12,
    SYMBOL_CONSTANT = 14,
    SYMBOL_STRING = 15,
    SYMBOL_ARRAY = 18,
    SYMBOL_OBJECT = 19,
    SYMBOL_STRUCT = 23
};

/* The commands whose calls stand in it, and what each is to an editor. */
static const struct outlined
{
    const char *name;
    unsigned kind;
    const char *says; /* Whose text is its name: its own, or that of a call in it; NULL for none. */
} commands[] = {{"document", SYMBOL_FILE, NULL},      {"use", SYMBOL_PACKAGE, NULL},
                {"include", SYMBOL_PACKAGE, NULL},    {"style", SYMBOL_CLASS, NULL},
                {"font", SYMBOL_CLASS, NULL},         {"command", SYMBOL_FUNCTION, NULL},
                {"artwork", SYMBOL_STRUCT, NULL},     {"paginate", SYMBOL_NAMESPACE, NULL},
                {"story", SYMBOL_NAMESPACE, NULL},    {"page", SYMBOL_MODULE, NULL},
                {"spread", SYMBOL_MODULE, NULL},      {"group", SYMBOL_OBJECT, NULL},
                {"frame", SYMBOL_FIELD, NULL},        {"heading", SYMBOL_STRING, "heading"},
                {"figure", SYMBOL_OBJECT, "caption"}, {"table", SYMBOL_ARRAY, "caption"}};

/* `bytes` of the file, held. */
static litryn_result hold_bytes(outline *o, litryn_language_bytes bytes, const char **out)
{
    char *text = NULL;
    *out = "";
    litryn_result r =
        bytes.length ? litryn_held_text_make(&o->texts, bytes.length, &text) : LITRYN_OK;
    if (r == LITRYN_OK && text)
    {
        r = litryn_source_copy(o->view->source, litryn_source_revision(o->view->source),
                               bytes.start, bytes.length, text);
        *out = text;
    }
    return r;
}

/* What the body `node` says, held: its words as a list of headings has them, maths between its
 * marks. */
static litryn_result hold_words(outline *o, size_t node, const char **out)
{
    const litryn_language_view *view = o->view;
    litryn_syntax_node_info body = {0};
    litryn_syntax_node_info opener = {0};
    litryn_authored_origin first = {0};
    litryn_vector around = {0}; /* litryn_authored_body: what holds the body's first byte. */
    litryn_vector words = {0};
    *out = "";
    litryn_result r = litryn_syntax_tree_node(view->syntax, node, &body);
    r = r == LITRYN_OK ? litryn_syntax_tree_node(view->syntax,
                                                 litryn_language_child(view->syntax, node), &opener)
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&around, view->allocator, sizeof(litryn_authored_body),
                                            _Alignof(litryn_authored_body))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&words, view->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_authored_reuse_content_path(
                             view->authored, opener.start + opener.length, 0, &around)
                       : r;
    const litryn_authored_body *bodies = around.data;
    if (r == LITRYN_OK && bodies[around.length - 1].start == body.start)
    {
        r = litryn_semantic_title(view->source, view->source_id, view->authored,
                                  bodies[around.length - 1].content, &words, &first);
        litryn_semantic_title_trim(&words);
    }
    r = r == LITRYN_OK && words.length
            ? litryn_held_text_hold(&o->texts, words.data, words.length, out)
            : r;
    litryn_vector_destroy(&around);
    litryn_vector_destroy(&words);
    return r;
}

/* The names `\\let` gives, each a symbol. */
static litryn_result add_values(outline *o, const litryn_language_call *call)
{
    const litryn_syntax_tree *syntax = o->view->syntax;
    litryn_result r = LITRYN_OK;
    litryn_syntax_node_info info;
    for (size_t child = litryn_language_child(syntax, call->arguments);
         r == LITRYN_OK && litryn_syntax_tree_node(syntax, child, &info) == LITRYN_OK;
         child = litryn_language_after(syntax, child))
    {
        litryn_syntax_node_info name;
        if (info.kind != LITRYN_SYNTAX_BINDING ||
            litryn_syntax_tree_node(syntax, litryn_language_child(syntax, child), &name) !=
                LITRYN_OK)
        {
            continue;
        }
        symbol s = {.start = info.start,
                    .end = info.start + info.length,
                    .named = {name.start, name.length},
                    .detail = "\\let",
                    .command = "let",
                    .kind = SYMBOL_CONSTANT,
                    .body = SIZE_MAX};
        r = hold_bytes(o, s.named, &s.name);
        r = r == LITRYN_OK ? litryn_vector_push(&o->symbols, &s, sizeof(s)) : r;
    }
    return r;
}

static const struct outlined *outlined_as(const litryn_language_view *view,
                                          litryn_language_bytes name)
{
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i)
    {
        if (litryn_language_spells(view->source, name, commands[i].name))
        {
            return commands + i;
        }
    }
    return NULL;
}

/* The body whose words name a call: its own, or that of the first call `says` in it. */
static size_t saying(const litryn_language_view *view, const litryn_language_call *call,
                     const char *says)
{
    if (litryn_language_spells(view->source, call->name, says))
    {
        return call->body;
    }
    litryn_language_calls calls = litryn_language_calls_in(view->syntax, call->body);
    for (litryn_language_call inner; litryn_language_next_call(&calls, &inner);)
    {
        if (litryn_language_spells(view->source, inner.name, says))
        {
            return inner.body;
        }
    }
    return LITRYN_SYNTAX_NONE;
}

/* How deep a heading is: its `level:`, one without. */
static size_t level_of(const litryn_language_view *view, const litryn_language_call *call)
{
    char digits[4] = {0};
    const litryn_language_bytes level =
        litryn_language_value(view->source, view->syntax, call, "level");
    const bool written = level.length && level.length < sizeof(digits) &&
                         litryn_source_copy(view->source, litryn_source_revision(view->source),
                                            level.start, level.length, digits) == LITRYN_OK;
    const unsigned long value = written ? strtoul(digits, NULL, 10) : 1;
    return value ? value : 1;
}

/* Opens the heading that is the last symbol, and closes those before it as deep or deeper. */
static litryn_result open_heading(outline *o)
{
    symbol *symbols = o->symbols.data;
    const size_t at = o->symbols.length - 1;
    const symbol *s = symbols + at;
    for (; o->headings.length; --o->headings.length)
    {
        symbol *last = symbols + ((const size_t *)o->headings.data)[o->headings.length - 1];
        const bool past = last->end <= s->start;
        if (!past && (last->body != s->body || last->level < s->level))
        {
            break;
        }
        last->end = past ? last->end : s->start;
    }
    return litryn_vector_push(&o->headings, &at, sizeof(at));
}

/* A call in a body that ends at `body`, SIZE_MAX at the root: there every one counts, elsewhere
 * only what has a name or says one. */
static litryn_result add_call(outline *o, const litryn_language_call *call, size_t body)
{
    const litryn_language_view *view = o->view;
    const struct outlined *command = outlined_as(view, call->name);
    if (!command)
    {
        return body == SIZE_MAX && litryn_language_spells(view->source, call->name, "let")
                   ? add_values(o, call)
                   : LITRYN_OK;
    }
    const litryn_language_bytes subject = litryn_language_unquoted(
        view->source, litryn_language_value(view->source, view->syntax, call, NULL));
    if (body != SIZE_MAX && !subject.length && !command->says)
    {
        return LITRYN_OK;
    }
    const litryn_language_bytes slashed = {call->name.start - 1, call->name.length + 1};
    const size_t words = command->says ? saying(view, call, command->says) : LITRYN_SYNTAX_NONE;
    symbol s = {.start = call->whole.start,
                .end = call->whole.start + call->whole.length,
                .named = subject.length ? subject : slashed,
                .name = "",
                .detail = "",
                .kind = command->kind,
                .command = command->name,
                .body = body};
    litryn_result r = words == LITRYN_SYNTAX_NONE ? LITRYN_OK : hold_words(o, words, &s.name);
    if (r == LITRYN_OK && s.name[0])
    {
        s.named = call->whole;
        r = hold_bytes(o, subject, &s.detail);
    }
    else if (r == LITRYN_OK)
    {
        r = hold_bytes(o, s.named, &s.name);
        r = r == LITRYN_OK && subject.length ? hold_bytes(o, slashed, &s.detail) : r;
    }
    const bool heading = command->kind == SYMBOL_STRING;
    if (heading)
    {
        /* It holds what follows it, up to the brace that closes the body or the file's end. */
        const size_t end = body == SIZE_MAX ? litryn_source_length(view->source) : body - 1;
        s.level = level_of(view, call);
        s.end = end > s.end ? end : s.end;
    }
    r = r == LITRYN_OK ? litryn_vector_push(&o->symbols, &s, sizeof(s)) : r;
    return r == LITRYN_OK && heading ? open_heading(o) : r;
}

static litryn_result outline_init(outline *o, const litryn_language_view *view)
{
    *o = (outline){.view = view};
    litryn_held_text_init(&o->texts, view->allocator);
    const litryn_result r =
        litryn_vector_init(&o->headings, view->allocator, sizeof(size_t), _Alignof(size_t));
    return r == LITRYN_OK
               ? litryn_vector_init(&o->symbols, view->allocator, sizeof(symbol), _Alignof(symbol))
               : r;
}

static void outline_destroy(outline *o)
{
    litryn_vector_destroy(&o->symbols);
    litryn_vector_destroy(&o->headings);
    litryn_held_text_destroy(&o->texts);
}

static bool is_body(litryn_syntax_kind kind)
{
    return kind == LITRYN_SYNTAX_CONTENT || kind == LITRYN_SYNTAX_LITERAL ||
           kind == LITRYN_SYNTAX_LUA_BODY;
}

/* A title supplies metadata but is never a section (LANGUAGE §8). The walk skips references
 * and style selectors in options. Read a printed title just as we read a heading. */
static litryn_result read_title(outline *o, const litryn_language_call *call, bool root,
                                bool *has_title)
{
    const litryn_language_view *view = o->view;
    size_t node = call->body;
    if (root && litryn_language_spells(view->source, call->name, "document"))
    {
        const size_t entry =
            litryn_language_entry(view->source, view->syntax, call->arguments, "title", SIZE_MAX);
        node = litryn_language_given(view->syntax, entry);
    }
    else if (root || node == LITRYN_SYNTAX_NONE ||
             !litryn_language_spells(view->source, call->name, "title"))
    {
        return LITRYN_OK;
    }

    const char *title = "";
    size_t start;
    size_t end;
    litryn_syntax_node_info info;
    litryn_result r = LITRYN_OK;
    if (litryn_syntax_tree_node(view->syntax, node, &info) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    if (litryn_syntax_literal_lines(view->syntax, node, &start, &end))
    {
        r = hold_bytes(o, (litryn_language_bytes){start, end - start}, &title);
    }
    else if (root && info.kind == LITRYN_SYNTAX_STRING)
    {
        const litryn_language_bytes value = {info.start, info.length};
        r = hold_bytes(o, litryn_language_unquoted(view->source, value), &title);
    }
    else if (!root)
    {
        r = hold_words(o, node, &title);
    }
    *has_title = r == LITRYN_OK && title[strspn(title, " \t\r\n")] != '\0';
    return r;
}

/* Reads the file once, from its start to its end. */
static litryn_result outline_read(outline *o, bool *has_title)
{
    const litryn_syntax_tree *syntax = o->view->syntax;
    litryn_syntax_walk walk;
    litryn_syntax_node_info info;
    size_t child;
    size_t next;
    litryn_vector bodies; /* size_t: where each body that holds the place reached ends. */
    litryn_result r =
        litryn_vector_init(&bodies, o->view->allocator, sizeof(size_t), _Alignof(size_t));
    size_t node = litryn_syntax_tree_root(syntax);
    size_t arguments_end = 0;
    size_t artwork_end = 0;
    r = r == LITRYN_OK ? litryn_syntax_walk_begin(syntax, node, &walk) : r;
    for (; r == LITRYN_OK && litryn_syntax_walk_next(&walk, &info, &child, &next); ++node)
    {
        /* Names in options select or refer to objects. A style for headings and a list
         * of figures introduce neither a heading nor a figure. */
        if (info.start < arguments_end)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_ARGUMENTS)
        {
            arguments_end = info.start + info.length;
            continue;
        }
        const size_t *ends = bodies.data;
        litryn_language_call call;
        while (bodies.length && ends[bodies.length - 1] <= info.start)
        {
            --bodies.length;
        }
        if (is_body(info.kind))
        {
            const size_t end = info.start + info.length;
            r = litryn_vector_push(&bodies, &end, sizeof(end));
        }
        else if (info.kind == LITRYN_SYNTAX_CONSTRUCT &&
                 litryn_language_call_of(syntax, node, &call))
        {
            r = add_call(o, &call, bodies.length ? ends[bodies.length - 1] : SIZE_MAX);
            if (r == LITRYN_OK && has_title && !*has_title)
            {
                /* A title in a drawing's frame does not name the document. */
                if (!bodies.length && litryn_language_spells(o->view->source, call.name, "artwork"))
                {
                    artwork_end = info.start + info.length;
                }
                else if (info.start >= artwork_end)
                {
                    r = read_title(o, &call, bodies.length == 0, has_title);
                }
            }
        }
    }
    litryn_vector_destroy(&bodies);
    return r;
}

litryn_result litryn_language_titled(const litryn_language_view *view, bool *has_title)
{
    outline o;
    litryn_result r = outline_init(&o, view);
    *has_title = false;
    r = r == LITRYN_OK ? outline_read(&o, has_title) : r;
    outline_destroy(&o);
    return r;
}

litryn_result litryn_language_sections(const litryn_language_view *view, litryn_json_writer *w,
                                       bool *has_title)
{
    outline o;
    litryn_result r = outline_init(&o, view);
    *has_title = false;
    r = r == LITRYN_OK ? outline_read(&o, has_title) : r;
    const symbol *symbols = o.symbols.data;
    litryn_json_put(w, "[");
    for (size_t i = 0; r == LITRYN_OK && i < o.symbols.length; ++i)
    {
        const symbol *s = symbols + i;
        litryn_json_put(w, "%s{\"command\":\"%s\",\"name\":", i ? "," : "", s->command);
        litryn_json_without(w, s->name, LITRYN_SEMANTIC_MATH_MARKS);
        if (s->level)
        {
            litryn_json_put(w, ",\"level\":%zu", s->level);
        }
        litryn_json_put(w, ",\"start\":%zu,\"end\":%zu}", s->start, s->end);
    }
    litryn_json_put(w, "]");
    outline_destroy(&o);
    return r == LITRYN_OK ? w->status : r;
}

/* One symbol up to what it holds. */
static litryn_result put_symbol(const outline *o, const symbol *s, litryn_json_writer *w)
{
    (void)litryn_json_put(w, "{\"name\":");
    (void)litryn_json_without(w, s->name, LITRYN_SEMANTIC_MATH_MARKS);
    (void)litryn_json_put(w, ",\"detail\":");
    (void)litryn_json_quoted(w, s->detail);
    (void)litryn_json_put(w, ",\"kind\":%u,\"range\":", s->kind);
    litryn_result r = litryn_language_put_range(o->view, w, s->start, s->end);
    (void)litryn_json_put(w, ",\"selectionRange\":");
    r = r == LITRYN_OK ? litryn_language_put_range(o->view, w, s->named.start,
                                                   s->named.start + s->named.length)
                       : r;
    (void)litryn_json_put(w, ",\"children\":[");
    return r == LITRYN_OK ? w->status : r;
}

/* Every symbol in its place among those that hold it. */
static litryn_result put_nested(const outline *o, litryn_json_writer *w)
{
    litryn_vector ends = {0}; /* Of the symbols being written. */
    litryn_result r =
        litryn_vector_init(&ends, o->view->allocator, sizeof(size_t), _Alignof(size_t));
    const symbol *symbols = o->symbols.data;
    bool first = true;
    for (size_t i = 0; r == LITRYN_OK && i <= o->symbols.length; ++i)
    {
        const size_t *end = ends.data;
        while (ends.length && (i == o->symbols.length || end[ends.length - 1] <= symbols[i].start))
        {
            (void)litryn_json_put(w, "]}");
            --ends.length;
            first = false;
        }
        if (i < o->symbols.length)
        {
            (void)litryn_json_put(w, first ? "" : ",");
            r = put_symbol(o, symbols + i, w);
            r = r == LITRYN_OK ? litryn_vector_push(&ends, &symbols[i].end, sizeof(size_t)) : r;
            first = true;
        }
    }
    litryn_vector_destroy(&ends);
    return r;
}

/* Every symbol by itself, in the file `uri` spells as JSON. */
static litryn_result put_flat(const outline *o, const litryn_json *json, size_t uri,
                              litryn_json_writer *w)
{
    const symbol *symbols = o->symbols.data;
    size_t length = 0;
    const char *file = litryn_json_written(json, uri, &length);
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < o->symbols.length; ++i)
    {
        (void)litryn_json_put(w, "%s{\"name\":", i ? "," : "");
        (void)litryn_json_without(w, symbols[i].name, LITRYN_SEMANTIC_MATH_MARKS);
        (void)litryn_json_put(w, ",\"kind\":%u,\"location\":{\"uri\":", symbols[i].kind);
        (void)litryn_json_bytes(w, file, length);
        (void)litryn_json_put(w, ",\"range\":");
        r = litryn_language_put_range(o->view, w, symbols[i].start, symbols[i].end);
        (void)litryn_json_put(w, "}}");
    }
    return r;
}

litryn_result litryn_language_symbols(const litryn_language_view *view, const litryn_json *json,
                                      size_t params, litryn_json_writer *w)
{
    outline o;
    litryn_result r = outline_init(&o, view);
    r = r == LITRYN_OK ? outline_read(&o, NULL) : r;
    const size_t uri =
        litryn_json_member(json, litryn_json_member(json, params, "textDocument"), "uri");
    if (r == LITRYN_OK && !view->client.nested && uri == LITRYN_JSON_NONE)
    {
        r = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)litryn_json_put(w, "[");
    r = r != LITRYN_OK ? r : !view->client.nested ? put_flat(&o, json, uri, w) : put_nested(&o, w);
    (void)litryn_json_put(w, "]");
    outline_destroy(&o);
    return r == LITRYN_OK ? w->status : r;
}

/* Lines [first, last] of the file, `last` hidden with those between when it is folded. */
typedef struct fold
{
    size_t first, last;
    bool comment;
} fold;

static int by_line(const void *left, const void *right)
{
    const fold *a = left;
    const fold *b = right;
    return a->first != b->first ? (a->first > b->first) - (a->first < b->first)
                                : (a->last < b->last) - (a->last > b->last);
}

/* The lines from the one byte `start` stands on to the one before byte `end`'s, when that leaves
 * any to hide. */
static litryn_result add_fold(const litryn_language_view *view, size_t start, size_t end,
                              litryn_vector *folds)
{
    const size_t last = litryn_line_index_line(view->lines, end);
    const fold f = {.first = litryn_line_index_line(view->lines, start), .last = last - (last > 0)};
    return f.last > f.first ? litryn_vector_push(folds, &f, sizeof(f)) : LITRYN_OK;
}

/* The bodies and option lists that take more than a line, and runs of comment lines. */
static litryn_result add_groups(const litryn_language_view *view, litryn_vector *folds)
{
    litryn_syntax_walk walk;
    litryn_syntax_node_info info;
    size_t child = LITRYN_SYNTAX_NONE;
    size_t next = LITRYN_SYNTAX_NONE;
    litryn_result r = litryn_syntax_walk_begin(view->syntax, 0, &walk);
    fold run = {.comment = true};
    bool running = false;
    while (r == LITRYN_OK && litryn_syntax_walk_next(&walk, &info, &child, &next))
    {
        if (info.kind == LITRYN_SYNTAX_COMMENT)
        {
            const size_t line = litryn_line_index_line(view->lines, info.start);
            const bool follows = running && line == run.last + 1;
            if (running && !follows && run.last > run.first)
            {
                r = litryn_vector_push(folds, &run, sizeof(run));
            }
            run.first = follows ? run.first : line;
            run.last = line;
            running = true;
        }
        else if (info.length && (is_body(info.kind) || info.kind == LITRYN_SYNTAX_ARGUMENTS))
        {
            r = add_fold(view, info.start, info.start + info.length - 1, folds);
        }
    }
    return r == LITRYN_OK && running && run.last > run.first
               ? litryn_vector_push(folds, &run, sizeof(run))
               : r;
}

litryn_result litryn_language_folds(const litryn_language_view *view, const litryn_json *json,
                                    size_t params, litryn_json_writer *w)
{
    (void)json;
    (void)params;
    outline o;
    litryn_vector folds = {0};
    if (!view->lines)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = outline_init(&o, view);
    r = r == LITRYN_OK ? litryn_vector_init(&folds, view->allocator, sizeof(fold), _Alignof(fold))
                       : r;
    r = r == LITRYN_OK ? add_groups(view, &folds) : r;
    /* What stands under a heading. */
    r = r == LITRYN_OK ? outline_read(&o, NULL) : r;
    const symbol *symbols = o.symbols.data;
    for (size_t i = 0; r == LITRYN_OK && i < o.symbols.length; ++i)
    {
        r = symbols[i].level ? add_fold(view, symbols[i].start, symbols[i].end, &folds) : r;
    }
    fold *all = folds.data;
    if (r == LITRYN_OK && folds.length > 1)
    {
        qsort(all, folds.length, sizeof(*all), by_line);
    }
    (void)litryn_json_put(w, "[");
    for (size_t i = 0; r == LITRYN_OK && i < folds.length; ++i)
    {
        /* An editor folds a line one way: the longest. */
        if (!i || all[i].first != all[i - 1].first)
        {
            r = litryn_json_put(w, "%s{\"startLine\":%zu,\"endLine\":%zu%s}", i ? "," : "",
                                all[i].first, all[i].last,
                                all[i].comment ? ",\"kind\":\"comment\"" : "");
        }
    }
    (void)litryn_json_put(w, "]");
    litryn_vector_destroy(&folds);
    outline_destroy(&o);
    return r == LITRYN_OK ? w->status : r;
}
