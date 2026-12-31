#include "edit_fragment.h"

#include "command_names.h"
#include "edit_general.h"
#include "prose_group.h"
#include "source_edits.h"
#include "syntax_internal.h"
#include "utf8.h"

#include <string.h>

enum
{
    FRAGMENT_NAME = 16 /* A built-in command's name is no longer. */
};

/* A fragment is read as the text of a story: its braces are this wrapper's. */
static const char wrapper[] = "\\story{";

struct litryn_fragment
{
    litryn_allocator allocator;
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_vector bytes; /* The wrapper, the fragment and `}`. */
    litryn_vector parts; /* litryn_fragment_part at offsets of `bytes` until read. */
    litryn_vector inner;
    litryn_vector names;
    litryn_vector opened; /* litryn_source_edit: what wrote its literal groups in braces. */
    size_t length;        /* The fragment's own bytes. */
    size_t body;          /* The text inside the wrapper. */
    bool lead, tail, plain;
};

typedef struct tree
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    litryn_u64 revision;
} tree;

static size_t first_child(const tree *t, size_t id)
{
    size_t child = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_first_child(t->syntax, id, &child) == LITRYN_OK ? child
                                                                              : LITRYN_SYNTAX_NONE;
}

static size_t next_sibling(const tree *t, size_t id)
{
    size_t next = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_next_sibling(t->syntax, id, &next) == LITRYN_OK ? next
                                                                              : LITRYN_SYNTAX_NONE;
}

static bool node(const tree *t, size_t id, litryn_syntax_node_info *out)
{
    return id != LITRYN_SYNTAX_NONE && litryn_syntax_tree_node(t->syntax, id, out) == LITRYN_OK;
}

static size_t child_of(const tree *t, size_t id, litryn_syntax_kind kind,
                       litryn_syntax_node_info *out)
{
    for (size_t child = first_child(t, id); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        if (node(t, child, out) && out->kind == kind)
        {
            return child;
        }
    }
    return LITRYN_SYNTAX_NONE;
}

/* The spelling of the command `id` calls, when it may be a built-in one's: its length, else 0. */
static size_t command_name(const tree *t, size_t id, unsigned char name[FRAGMENT_NAME],
                           litryn_syntax_node_info *whole)
{
    return child_of(t, id, LITRYN_SYNTAX_QUALIFIED_NAME, whole) != LITRYN_SYNTAX_NONE &&
                   whole->length <= FRAGMENT_NAME &&
                   litryn_source_copy(t->source, t->revision, whole->start, whole->length, name) ==
                       LITRYN_OK
               ? whole->length
               : 0;
}

static bool spelled(const unsigned char *name, size_t length, const char *const *list, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (strlen(list[i]) == length && !memcmp(list[i], name, length))
        {
            return true;
        }
    }
    return false;
}

/* Calls that end the paragraph before them (LANGUAGE "Blocks inside a paragraph"), and those that
 * may also stand among its lines. */
static const char *const flows[] = {"heading", "block", "title", "author", "quote"};
static const char *const parting[] = {"heading",  "block",    "title",     "author",
                                      "contents", "endnotes", "blankline", "break"};
static const char *const among[] = {"list", "verbatim", "equation", "quote", "figure", "table"};
static const char *const in_text[] = {"format", "color", "nobreak", "link", "verb"};

static bool named(const tree *t, size_t id, const char *const *list, size_t count)
{
    unsigned char name[FRAGMENT_NAME];
    litryn_syntax_node_info whole;
    return spelled(name, command_name(t, id, name, &whole), list, count);
}

static bool byte_at(const tree *t, size_t at, unsigned char *out)
{
    return litryn_source_copy(t->source, t->revision, at, 1, out) == LITRYN_OK;
}

static bool blank(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

/* Where the last character the text node `id` shows ends, inside the wrappers that end with it. */
static size_t shown_end(const tree *t, size_t id, size_t end)
{
    for (;;)
    {
        litryn_syntax_node_info info;
        if (!node(t, id, &info))
        {
            return end;
        }
        size_t body = id;
        if (info.kind == LITRYN_SYNTAX_CONSTRUCT)
        {
            litryn_syntax_node_info part;
            body = child_of(t, id, LITRYN_SYNTAX_CONTENT, &part);
            body =
                body == LITRYN_SYNTAX_NONE ? child_of(t, id, LITRYN_SYNTAX_LITERAL, &part) : body;
            if (body == LITRYN_SYNTAX_NONE ||
                !named(t, id, in_text, sizeof(in_text) / sizeof(*in_text)))
            {
                return end;
            }
        }
        else if (info.kind != LITRYN_SYNTAX_STRONG && info.kind != LITRYN_SYNTAX_EMPHASIS &&
                 info.kind != LITRYN_SYNTAX_STRIKE && info.kind != LITRYN_SYNTAX_UNDERLINE &&
                 info.kind != LITRYN_SYNTAX_SUPERSCRIPT && info.kind != LITRYN_SYNTAX_SUBSCRIPT)
        {
            return end;
        }
        size_t closer = LITRYN_SYNTAX_NONE;
        size_t last = LITRYN_SYNTAX_NONE;
        for (size_t child = first_child(t, body); child != LITRYN_SYNTAX_NONE;
             child = next_sibling(t, child))
        {
            last = closer;
            closer = child;
        }
        if (!node(t, closer, &info) || info.kind != LITRYN_SYNTAX_TOKEN)
        {
            return end;
        }
        end = info.start;
        id = last;
    }
}

/* A run of text between breaks: what it holds, from its first shown byte to its last. */
typedef struct run
{
    size_t start, end, count, only, last;
    bool block; /* It holds a list, a table, a formula or another block among its lines. */
} run;

static litryn_result parts_of(const tree *t, size_t body, litryn_vector *out, litryn_vector *kept);

/* A list's items as parts, each its item's; none unless every child is one. */
static litryn_result items_of(const tree *t, size_t list, litryn_vector *out)
{
    static const char *const item[] = {"item"};
    litryn_syntax_node_info info;
    const size_t body = child_of(t, list, LITRYN_SYNTAX_CONTENT, &info);
    const size_t before = out->length;
    litryn_result r = LITRYN_OK;
    for (size_t child = first_child(t, body);
         r == LITRYN_OK && body != LITRYN_SYNTAX_NONE && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        for (size_t call = child; r == LITRYN_OK && call != LITRYN_SYNTAX_NONE;)
        {
            if (!node(t, call, &info))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT ||
                info.kind == LITRYN_SYNTAX_PARAGRAPH)
            {
                call = first_child(t, call);
                continue;
            }
            if (info.kind == LITRYN_SYNTAX_CONSTRUCT && named(t, call, item, 1))
            {
                litryn_fragment_part part = {.start = info.start, .end = info.start + info.length};
                litryn_syntax_node_info text;
                const size_t held = child_of(t, call, LITRYN_SYNTAX_CONTENT, &text);
                litryn_vector inner = {0};
                r = litryn_vector_init(&inner, out->allocator, sizeof(part),
                                       _Alignof(litryn_fragment_part));
                r = r == LITRYN_OK && held != LITRYN_SYNTAX_NONE ? parts_of(t, held, &inner, NULL)
                                                                 : r;
                const litryn_fragment_part *own = inner.data;
                part.caret = r == LITRYN_OK && inner.length ? own[inner.length - 1].caret : 0;
                if (r == LITRYN_OK && inner.length == 1 && own->text)
                {
                    part.text_start = own->text_start;
                    part.text_end = own->text_end;
                    part.in_line = own->in_line;
                    part.text = part.header = true;
                }
                litryn_vector_destroy(&inner);
                r = r == LITRYN_OK ? litryn_vector_append(out, &part, 1) : r;
            }
            else if (info.kind != LITRYN_SYNTAX_TOKEN && info.kind != LITRYN_SYNTAX_TRIVIA &&
                     info.kind != LITRYN_SYNTAX_BLANK_LINE && info.kind != LITRYN_SYNTAX_COMMENT &&
                     info.kind != LITRYN_SYNTAX_SOFT_NEWLINE)
            {
                out->length = before;
                return LITRYN_OK;
            }
            call = call == child ? LITRYN_SYNTAX_NONE : next_sibling(t, call);
        }
    }
    return r;
}

/* The part a block's call makes: its one paragraph's text, when it holds one; the parts of one
 * holding more are `kept`. */
static litryn_result block_part(const tree *t, size_t id, litryn_vector *out, litryn_vector *kept)
{
    static const char *const list[] = {"list"};
    static const char *const listing[] = {"verbatim"};
    static const char *const breaks[] = {"break"};
    litryn_syntax_node_info info;
    if (!node(t, id, &info))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_fragment_part part = {
        .start = info.start, .end = info.start + info.length, .breaks = named(t, id, breaks, 1)};
    litryn_vector inner = {0};
    litryn_result r =
        litryn_vector_init(&inner, out->allocator, sizeof(part), _Alignof(litryn_fragment_part));
    litryn_syntax_node_info text;
    if (r == LITRYN_OK && named(t, id, list, 1))
    {
        r = items_of(t, id, &inner);
        part.list = inner.length != 0;
    }
    else if (r == LITRYN_OK && named(t, id, flows, sizeof(flows) / sizeof(*flows)))
    {
        const size_t body = child_of(t, id, LITRYN_SYNTAX_CONTENT, &text);
        r = body != LITRYN_SYNTAX_NONE ? parts_of(t, body, &inner, NULL) : r;
    }
    else if (r == LITRYN_OK && named(t, id, listing, 1))
    {
        const size_t body = child_of(t, id, LITRYN_SYNTAX_LITERAL, &text);
        part.code = body != LITRYN_SYNTAX_NONE;
        if (part.code &&
            child_of(t, body, LITRYN_SYNTAX_LITERAL_PAYLOAD, &text) != LITRYN_SYNTAX_NONE)
        {
            part.caret = text.start + text.length;
        }
    }
    const litryn_fragment_part *own = inner.data;
    part.caret = r == LITRYN_OK && inner.length ? own[inner.length - 1].caret : part.caret;
    if (r == LITRYN_OK && inner.length == 1 && own->text)
    {
        part.text_start = own->text_start;
        part.text_end = own->text_end;
        part.in_line = own->in_line;
        part.text = part.header = true;
    }
    if (r == LITRYN_OK && kept && inner.length &&
        child_of(t, id, LITRYN_SYNTAX_CONTENT, &text) != LITRYN_SYNTAX_NONE)
    {
        part.inner = kept->length;
        part.inner_count = inner.length;
        part.open_end = text.start + 1;
        r = litryn_vector_append(kept, inner.data, inner.length);
    }
    litryn_vector_destroy(&inner);
    return r == LITRYN_OK ? litryn_vector_append(out, &part, 1) : r;
}

static litryn_result end_run(const tree *t, run *text, litryn_vector *out, litryn_vector *kept)
{
    const run held = *text;
    *text = (run){.only = LITRYN_SYNTAX_NONE, .last = LITRYN_SYNTAX_NONE};
    if (!held.count)
    {
        return LITRYN_OK;
    }
    if (held.block && held.count == 1)
    {
        return block_part(t, held.only, out, kept);
    }
    static const char *const verb[] = {"verb"};
    const litryn_fragment_part part = {.start = held.start,
                                       .end = held.end,
                                       .code = held.count == 1 && named(t, held.only, verb, 1),
                                       .text_start = held.start,
                                       .text_end = held.end,
                                       .caret = shown_end(t, held.last, held.end),
                                       .text = true,
                                       .in_line = !held.block};
    return litryn_vector_append(out, &part, 1);
}

/* One walk finds the same boundaries when a paste needs the text in lines.
 * Only containers with a known textual reading order may give up their structure. */
typedef enum division
{
    KEEP_BLOCKS,
    LINES,
    LIST_ITEMS,
    TABLE_ROWS,
    ROW_CELLS
} division;

static litryn_result divide(const tree *, size_t, litryn_vector *, litryn_vector *, division);

static litryn_result lines_in(const tree *t, size_t call, litryn_vector *out, division where)
{
    unsigned char name[FRAGMENT_NAME + 1];
    litryn_syntax_node_info info;
    const size_t length = command_name(t, call, name, &info);
    name[length] = 0;
    const char *word = (const char *)name;
    if (where == LINES && !strcmp(word, "blankline") &&
        child_of(t, call, LITRYN_SYNTAX_CONTENT, &info) == LITRYN_SYNTAX_NONE &&
        child_of(t, call, LITRYN_SYNTAX_ARGUMENTS, &info) == LITRYN_SYNTAX_NONE)
    {
        const litryn_fragment_part empty = {.in_line = true};
        return litryn_vector_append(out, &empty, 1);
    }
    if (where == LINES && !strcmp(word, "verbatim"))
    {
        const size_t held = child_of(t, call, LITRYN_SYNTAX_LITERAL, &info);
        if (held != LITRYN_SYNTAX_NONE &&
            child_of(t, held, LITRYN_SYNTAX_LITERAL_PAYLOAD, &info) != LITRYN_SYNTAX_NONE)
        {
            /* The plain text has already lost the listing's shared indentation. */
            const litryn_fragment_part code = {.start = info.start,
                                               .end = info.start + info.length,
                                               .code = true,
                                               .in_line = true};
            return litryn_vector_append(out, &code, 1);
        }
    }
    const bool item = where == LIST_ITEMS && !strcmp(word, "item");
    const bool row = where == TABLE_ROWS && !strcmp(word, "row");
    const bool cell = where == ROW_CELLS && !strcmp(word, "cell");
    const bool list = where == LINES && !strcmp(word, "list");
    const bool table = where == LINES && !strcmp(word, "table");
    const bool prose =
        where == LINES && spelled(name, length, flows, sizeof(flows) / sizeof(*flows));
    const size_t body = child_of(t, call, LITRYN_SYNTAX_CONTENT, &info);
    const size_t first = out->length;
    litryn_result r = LITRYN_OK;
    if (body != LITRYN_SYNTAX_NONE && (item || row || cell || list || table || prose))
    {
        const division next = list ? LIST_ITEMS : table ? TABLE_ROWS : row ? ROW_CELLS : LINES;
        r = divide(t, body, out, NULL, next);
    }
    if (r == LITRYN_OK && out->length == first)
    {
        /* No textual counterpart. The caller must keep the original refusal. */
        const litryn_fragment_part block = {0};
        return litryn_vector_append(out, &block, 1);
    }
    if (r == LITRYN_OK && item)
    {
        ((litryn_fragment_part *)out->data)[first].list = true;
    }
    return r;
}

/* The paragraphs and blocks of a body, appended to `out` in order. */
static litryn_result parts_among(const tree *t, size_t owner, run *text, litryn_vector *out,
                                 litryn_vector *kept, division where)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = first_child(t, owner); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        if (!node(t, child, &info))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t start = info.start;
        size_t end = info.start + info.length;
        if (info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            r = parts_among(t, child, text, out, kept, where);
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_BLANK_LINE ||
            (where == ROW_CELLS && info.kind == LITRYN_SYNTAX_CELL_SEPARATOR))
        {
            r = end_run(t, text, out, kept);
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_TOKEN || info.kind == LITRYN_SYNTAX_TRIVIA ||
            info.kind == LITRYN_SYNTAX_SOFT_NEWLINE || info.kind == LITRYN_SYNTAX_COMMENT)
        {
            continue;
        }
        if (info.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            unsigned char x = 0;
            while (end > start && byte_at(t, end - 1, &x) && blank(x))
            {
                --end;
            }
            while (!text->count && start < end && byte_at(t, start, &x) && blank(x))
            {
                ++start;
            }
            if (start == end)
            {
                continue;
            }
        }
        const bool call = info.kind == LITRYN_SYNTAX_CONSTRUCT;
        const bool apart = call && named(t, child, parting, sizeof(parting) / sizeof(*parting));
        const bool block = call && named(t, child, among, sizeof(among) / sizeof(*among));
        static const char *const cell[] = {"cell"};
        if (where != KEEP_BLOCKS && (apart || block || where == LIST_ITEMS || where == TABLE_ROWS ||
                                     (where == ROW_CELLS && call && named(t, child, cell, 1))))
        {
            r = end_run(t, text, out, kept);
            r = r == LITRYN_OK ? lines_in(t, child, out, where) : r;
            continue;
        }
        if (apart)
        {
            r = end_run(t, text, out, kept);
            r = r == LITRYN_OK ? block_part(t, child, out, kept) : r;
            continue;
        }
        text->start = text->count ? text->start : start;
        text->only = text->count ? LITRYN_SYNTAX_NONE : child;
        text->end = end;
        text->last = child;
        text->block = text->block || block;
        ++text->count;
    }
    return r;
}

static litryn_result divide(const tree *t, size_t body, litryn_vector *out, litryn_vector *kept,
                            division where)
{
    run text = {.only = LITRYN_SYNTAX_NONE, .last = LITRYN_SYNTAX_NONE};
    const litryn_result r = parts_among(t, body, &text, out, kept, where);
    return r == LITRYN_OK ? end_run(t, &text, out, kept) : r;
}

static litryn_result parts_of(const tree *t, size_t body, litryn_vector *out, litryn_vector *kept)
{
    return divide(t, body, out, kept, KEEP_BLOCKS);
}

/* The value a call gives its option `subject`, by name or, for its subject (`first`), written
 * first, of the syntax kind `value`: its bytes, and what goes when the option does. */
static bool subject_of(const tree *t, size_t call, const char *subject, bool first,
                       litryn_syntax_kind value, litryn_fragment_name *out)
{
    litryn_syntax_node_info list;
    const size_t arguments = child_of(t, call, LITRYN_SYNTAX_ARGUMENTS, &list);
    size_t count = 0;
    size_t previous = 0; /* Where the argument before ends. */
    bool found = false;
    for (size_t child = first_child(t, arguments);
         arguments != LITRYN_SYNTAX_NONE && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        litryn_syntax_node_info held;
        if (!node(t, child, &info) ||
            (info.kind != LITRYN_SYNTAX_POSITIONAL_ARGUMENT && info.kind != LITRYN_SYNTAX_BINDING))
        {
            continue;
        }
        if (found && count == 1)
        {
            out->option_end = info.start; /* Written first: up to the next one. */
        }
        ++count;
        bool names = first && info.kind == LITRYN_SYNTAX_POSITIONAL_ARGUMENT && count == 1;
        if (info.kind == LITRYN_SYNTAX_BINDING)
        {
            unsigned char word[FRAGMENT_NAME];
            litryn_syntax_node_info label;
            names = node(t, first_child(t, child), &label) && label.length == strlen(subject) &&
                    label.length <= FRAGMENT_NAME &&
                    litryn_source_copy(t->source, t->revision, label.start, label.length, word) ==
                        LITRYN_OK &&
                    !memcmp(word, subject, label.length);
        }
        if (!found && names && child_of(t, child, value, &held) != LITRYN_SYNTAX_NONE)
        {
            const bool quoted = value == LITRYN_SYNTAX_STRING && held.length >= 2;
            out->start = held.start + quoted;
            out->length = held.length - (quoted ? 2 : 0);
            out->option_start = count == 1 ? info.start : previous;
            out->option_end = info.start + info.length;
            found = true;
        }
        previous = info.start + info.length;
    }
    if (found && count == 1)
    {
        out->option_start = list.start;
        out->option_end = list.start + list.length;
    }
    return found;
}

/* What a call names, appended to `out`. */
static litryn_result call_names(const tree *t, size_t id, litryn_vector *out)
{
    /* What stands in no text, and is no part of what does. */
    const unsigned outside = LITRYN_STANDS_DECLARATION | LITRYN_STANDS_PAGE | LITRYN_STANDS_SPREAD |
                             LITRYN_STANDS_FRAME | LITRYN_STANDS_BODY | LITRYN_STANDS_CHOICE;
    unsigned char name[FRAGMENT_NAME + 1];
    litryn_syntax_node_info whole = {0};
    const size_t length = command_name(t, id, name, &whole);
    name[length] = '\0';
    litryn_syntax_node_info call = {0};
    (void)node(t, id, &call);
    litryn_fragment_name found = {.start = whole.start,
                                  .length = whole.length,
                                  .call_start = call.start,
                                  .call_end = call.start + call.length};
    const litryn_built_in_command *command = litryn_command_find(name, length);
    if (!command)
    {
        found.kind = LITRYN_FRAGMENT_CALL;
        return litryn_vector_append(out, &found, 1);
    }
    const char *subject = command->subject;
    litryn_result r = LITRYN_OK;
    if (!strcmp(subject, "file") && !strcmp((const char *)name, "image"))
    {
        if (subject_of(t, id, subject, true, LITRYN_SYNTAX_STRING, &found))
        {
            found.kind = LITRYN_FRAGMENT_FILE;
            r = litryn_vector_append(out, &found, 1);
        }
        return r;
    }
    if (command->stands & outside)
    {
        found.kind = LITRYN_FRAGMENT_DECLARATION;
        r = litryn_vector_append(out, &found, 1);
    }
    if (r == LITRYN_OK && !strcmp(subject, "target"))
    {
        const bool names = subject_of(t, id, subject, true, LITRYN_SYNTAX_SYMBOL, &found);
        if (names || subject_of(t, id, subject, true, LITRYN_SYNTAX_STRING, &found))
        {
            found.kind = names ? LITRYN_FRAGMENT_TARGET : LITRYN_FRAGMENT_ADDRESS;
            r = litryn_vector_append(out, &found, 1);
        }
    }
    if (r == LITRYN_OK &&
        subject_of(t, id, "id", !strcmp(subject, "id"), LITRYN_SYNTAX_SYMBOL, &found))
    {
        found.kind = LITRYN_FRAGMENT_ID;
        r = litryn_vector_append(out, &found, 1);
    }
    return r;
}

static litryn_result names_among(const tree *t, size_t owner, litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = first_child(t, owner); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        if (!node(t, child, &info))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (info.kind == LITRYN_SYNTAX_LUA || info.kind == LITRYN_SYNTAX_LUA_BODY)
        {
            /* A \\lua call by its name; a command's body stands under its declaration. */
            const bool call = info.kind == LITRYN_SYNTAX_LUA && info.length > 3;
            const litryn_fragment_name found = {.kind = LITRYN_FRAGMENT_LUA,
                                                .start = info.start + call,
                                                .length = call ? 3 : info.length};
            r = litryn_vector_append(out, &found, 1);
            continue;
        }
        r = info.kind == LITRYN_SYNTAX_CONSTRUCT ? call_names(t, child, out) : r;
        r = r == LITRYN_OK && info.child_count ? names_among(t, child, out) : r;
    }
    return r;
}

litryn_result litryn_source_names(const litryn_source *source, const litryn_syntax_tree *syntax,
                                  litryn_vector *names)
{
    if (!source || !syntax || !names)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const tree t = {source, syntax, litryn_source_revision(source)};
    return litryn_syntax_tree_source_revision(syntax) == t.revision
               ? names_among(&t, litryn_syntax_tree_root(syntax), names)
               : LITRYN_ERROR_REVISION_MISMATCH;
}

/* The next call standing at the root of a document after `*child`, SIZE_MAX first. */
static size_t root_call(const tree *t, size_t *child, litryn_syntax_node_info *out)
{
    *child = *child == LITRYN_SYNTAX_NONE ? first_child(t, litryn_syntax_tree_root(t->syntax))
                                          : next_sibling(t, *child);
    for (; *child != LITRYN_SYNTAX_NONE; *child = next_sibling(t, *child))
    {
        for (size_t id = *child; node(t, id, out); id = first_child(t, id))
        {
            if (out->kind == LITRYN_SYNTAX_CONSTRUCT || out->kind == LITRYN_SYNTAX_LUA)
            {
                return id;
            }
            if (out->kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT &&
                out->kind != LITRYN_SYNTAX_PARAGRAPH)
            {
                break;
            }
        }
    }
    return LITRYN_SYNTAX_NONE;
}

static litryn_result copy_bytes(const tree *t, size_t start, size_t length, litryn_vector *out)
{
    litryn_result r = litryn_vector_reserve(out, out->length + length);
    r = r == LITRYN_OK && length ? litryn_source_copy(t->source, t->revision, start, length,
                                                      (unsigned char *)out->data + out->length)
                                 : r;
    out->length += r == LITRYN_OK ? length : 0;
    return r;
}

litryn_result litryn_source_declarations(const litryn_source *source,
                                         const litryn_syntax_tree *syntax, litryn_vector *out)
{
    static const char *const holders[] = {"page", "paginate", "story", "spread"};
    if (!source || !syntax || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const tree t = {source, syntax, litryn_source_revision(source)};
    litryn_result r = litryn_syntax_tree_source_revision(syntax) == t.revision
                          ? LITRYN_OK
                          : LITRYN_ERROR_REVISION_MISMATCH;
    litryn_syntax_node_info call;
    size_t child = LITRYN_SYNTAX_NONE;
    for (size_t id; r == LITRYN_OK && (id = root_call(&t, &child, &call)) != LITRYN_SYNTAX_NONE;)
    {
        litryn_syntax_node_info body;
        const bool holds = call.kind == LITRYN_SYNTAX_CONSTRUCT &&
                           named(&t, id, holders, sizeof(holders) / sizeof(*holders)) &&
                           child_of(&t, id, LITRYN_SYNTAX_CONTENT, &body) != LITRYN_SYNTAX_NONE;
        r = copy_bytes(&t, call.start, holds ? body.start - call.start : call.length, out);
        r = r == LITRYN_OK ? litryn_vector_append(out, holds ? "{}\n" : "\n", holds ? 3 : 1) : r;
    }
    return r;
}

litryn_result litryn_source_declared_as(const litryn_source *source,
                                        const litryn_syntax_tree *syntax, const void *name,
                                        size_t length, litryn_source_declared *out,
                                        litryn_vector *names)
{
    static const char *const callable[] = {"command", "artwork"};
    if (!source || !syntax || !name || !out || !names)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_source_declared){0};
    const tree t = {source, syntax, litryn_source_revision(source)};
    litryn_result r = litryn_syntax_tree_source_revision(syntax) == t.revision
                          ? LITRYN_OK
                          : LITRYN_ERROR_REVISION_MISMATCH;
    litryn_syntax_node_info call;
    size_t child = LITRYN_SYNTAX_NONE;
    for (size_t id; r == LITRYN_OK && (id = root_call(&t, &child, &call)) != LITRYN_SYNTAX_NONE;)
    {
        unsigned char word[FRAGMENT_NAME + 1];
        litryn_syntax_node_info whole;
        litryn_fragment_name own = {0};
        const size_t spelling = command_name(&t, id, word, &whole);
        const char *subject = spelling && spelled(word, spelling, callable, 2)
                                  ? litryn_command_subject(word, spelling)
                                  : NULL;
        if (!subject || !subject_of(&t, id, subject, true, LITRYN_SYNTAX_SYMBOL, &own) ||
            own.length != length)
        {
            continue;
        }
        litryn_vector read = {0};
        r = litryn_vector_init(&read, names->allocator, 1, 1);
        r = r == LITRYN_OK ? copy_bytes(&t, own.start, length, &read) : r;
        const bool same = r == LITRYN_OK && !memcmp(read.data, name, length);
        litryn_vector_destroy(&read);
        if (same)
        {
            const size_t before = names->length;
            r = names_among(&t, id, names);
            const litryn_fragment_name *met = names->data;
            for (size_t i = before; r == LITRYN_OK && i < names->length; ++i)
            {
                out->lua = out->lua || met[i].kind == LITRYN_FRAGMENT_LUA;
            }
            out->declared = true;
        }
    }
    return r;
}

/* Whether the text of `owner` is plain characters alone. */
static bool characters(const tree *t, size_t owner)
{
    for (size_t child = first_child(t, owner); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        if (!node(t, child, &info) ||
            (info.kind == LITRYN_SYNTAX_PARAGRAPH
                 ? !characters(t, child)
                 : info.kind != LITRYN_SYNTAX_TOKEN && info.kind != LITRYN_SYNTAX_TRIVIA &&
                       info.kind != LITRYN_SYNTAX_RAW_CONTENT &&
                       info.kind != LITRYN_SYNTAX_PROSE_ESCAPE &&
                       info.kind != LITRYN_SYNTAX_SOFT_NEWLINE &&
                       info.kind != LITRYN_SYNTAX_BLANK_LINE))
        {
            return false;
        }
    }
    return true;
}

/* The bytes as a story's text, their line endings line feeds; false when no text is so written. */
static litryn_result wrapped(const unsigned char *bytes, size_t length, litryn_vector *out,
                             bool *well_formed)
{
    *well_formed = false;
    litryn_result r = litryn_vector_append(out, wrapper, sizeof(wrapper) - 1);
    r = r == LITRYN_OK ? litryn_vector_reserve(out, out->length + length + 1) : r;
    for (size_t at = 0; r == LITRYN_OK && at < length;)
    {
        const size_t scalar = litryn_utf8_scalar_at(bytes + at, length - at);
        if (!scalar || !bytes[at])
        {
            return LITRYN_OK;
        }
        if (bytes[at] == '\r')
        {
            r = litryn_vector_append(out, "\n", 1);
            at += at + 1 < length && bytes[at + 1] == '\n' ? 2 : 1;
            continue;
        }
        r = litryn_vector_append(out, bytes + at, scalar);
        at += scalar;
    }
    *well_formed = r == LITRYN_OK;
    return r == LITRYN_OK ? litryn_vector_append(out, "}", 1) : r;
}

static litryn_result parse(litryn_fragment *f)
{
    f->length = f->bytes.length - sizeof(wrapper);
    litryn_result r =
        litryn_source_create(f->allocator, f->bytes.data, f->bytes.length, &f->source);
    r = r == LITRYN_OK ? litryn_token_stream_create(f->allocator, &f->tokens) : r;
    r = r == LITRYN_OK ? litryn_syntax_tree_create(f->allocator, &f->syntax) : r;
    r = r == LITRYN_OK
            ? litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source))
            : r;
    return r == LITRYN_OK ? litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                                     litryn_source_revision(f->source))
                          : r;
}

/* Where the closer of each literal group stands, in order: a place in its text. */
static litryn_result closers_of(const tree *t, litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    for (size_t id = 0; r == LITRYN_OK && id < litryn_syntax_tree_node_count(t->syntax); ++id)
    {
        litryn_syntax_node_info info;
        if (!node(t, id, &info) || info.kind != LITRYN_SYNTAX_LITERAL)
        {
            continue;
        }
        size_t last = first_child(t, id);
        for (size_t next = last; next != LITRYN_SYNTAX_NONE; next = next_sibling(t, last))
        {
            last = next;
        }
        r = node(t, last, &info) ? litryn_vector_append(out, &info.start, 1) : r;
    }
    return r;
}

/* The literal groups of its prose written in braces, and the fragment read again. */
static litryn_result open_groups(litryn_fragment *f)
{
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    litryn_vector places = {0};
    litryn_vector written = {0};
    litryn_result r = litryn_vector_init(&places, f->allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK ? litryn_vector_init(&written, f->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? closers_of(&t, &places) : r;
    r = r == LITRYN_OK ? litryn_general_edit_groups_open(f->source, t.revision, f->syntax,
                                                         places.data, places.length, &f->opened)
                       : r;
    if (r == LITRYN_OK && f->opened.length)
    {
        litryn_source_edit edit = {0};
        r = litryn_edits_join(f->source, t.revision, f->opened.data, f->opened.length, &written,
                              &edit);
        const size_t end = edit.start + edit.delete_length;
        litryn_vector bytes = {0};
        r = r == LITRYN_OK ? litryn_vector_init(&bytes, f->allocator, 1, 1) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&bytes, f->bytes.data, edit.start) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&bytes, edit.insert, edit.insert_length) : r;
        r = r == LITRYN_OK ? litryn_vector_append(&bytes, (unsigned char *)f->bytes.data + end,
                                                  f->bytes.length - end)
                           : r;
        litryn_vector_destroy(&f->bytes);
        f->bytes = bytes;
        litryn_syntax_tree_destroy(f->syntax);
        litryn_token_stream_destroy(f->tokens);
        litryn_source_destroy(f->source);
        f->syntax = NULL;
        f->tokens = NULL;
        f->source = NULL;
        r = r == LITRYN_OK ? parse(f) : r;
    }
    litryn_vector_destroy(&written);
    litryn_vector_destroy(&places);
    return r;
}

/* The breaks and spaces at the fragment's edges: a break before its first text, or after its
 * last, is a part holding none. */
static litryn_result edges(litryn_fragment *f)
{
    const unsigned char *bytes = (const unsigned char *)f->bytes.data + sizeof(wrapper) - 1;
    size_t first = 0;
    size_t last = f->length;
    size_t before = 0;
    size_t after = 0;
    while (first < f->length && blank(bytes[first]))
    {
        before += bytes[first++] == '\n';
    }
    while (last > first && blank(bytes[last - 1]))
    {
        after += bytes[--last] == '\n';
    }
    f->lead = first > 0 && first < f->length && before < 2;
    f->tail = last < f->length && last > first && after < 2;
    litryn_result r = LITRYN_OK;
    if (f->parts.length && before >= 2)
    {
        const litryn_fragment_part none = {.text = true, .in_line = true};
        r = litryn_vector_append(&f->parts, &none, 1);
        litryn_fragment_part *parts = f->parts.data;
        if (r == LITRYN_OK)
        {
            memmove(parts + 1, parts, (f->parts.length - 1) * sizeof(*parts));
            parts[0] = none;
        }
    }
    if (r == LITRYN_OK && f->parts.length && after >= 2)
    {
        const litryn_fragment_part none = {.start = f->length,
                                           .end = f->length,
                                           .text_start = f->length,
                                           .text_end = f->length,
                                           .caret = f->length,
                                           .text = true,
                                           .in_line = true};
        r = litryn_vector_append(&f->parts, &none, 1);
    }
    return r;
}

/* Offsets of the wrapped bytes made the fragment's own. */
static void unwrap(litryn_fragment *f)
{
    const size_t by = sizeof(wrapper) - 1;
    litryn_vector *lists[] = {&f->parts, &f->inner};
    for (size_t k = 0; k < 2; ++k)
    {
        litryn_fragment_part *part = lists[k]->data;
        for (size_t i = 0; i < lists[k]->length; ++i)
        {
            part[i].start -= by;
            part[i].end -= by;
            part[i].text_start -= part[i].text ? by : 0;
            part[i].text_end -= part[i].text ? by : 0;
            part[i].caret -= part[i].caret ? by : 0;
            part[i].open_end -= part[i].inner_count ? by : 0;
        }
    }
    litryn_fragment_name *name = f->names.data;
    for (size_t i = 0; i < f->names.length; ++i)
    {
        name[i].start -= by;
        name[i].call_start -= name[i].call_end ? by : 0;
        name[i].call_end -= name[i].call_end ? by : 0;
        name[i].option_start -= name[i].option_end ? by : 0;
        name[i].option_end -= name[i].option_end ? by : 0;
    }
}

litryn_result litryn_fragment_read(litryn_allocator allocator, const void *bytes, size_t length,
                                   litryn_fragment **out)
{
    if (!out || (!bytes && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    litryn_fragment *f = NULL;
    litryn_result r =
        litryn_allocate(allocator, sizeof(*f), _Alignof(litryn_fragment), (void **)&f);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *f = (litryn_fragment){.allocator = allocator};
    r = litryn_vector_init(&f->bytes, allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_vector_init(&f->parts, allocator, sizeof(litryn_fragment_part),
                                            _Alignof(litryn_fragment_part))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&f->inner, allocator, sizeof(litryn_fragment_part),
                                            _Alignof(litryn_fragment_part))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&f->names, allocator, sizeof(litryn_fragment_name),
                                            _Alignof(litryn_fragment_name))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&f->opened, allocator, sizeof(litryn_source_edit),
                                            _Alignof(litryn_source_edit))
                       : r;
    bool alone = false;
    r = r == LITRYN_OK ? wrapped(bytes, length, &f->bytes, &alone) : r;
    if (r == LITRYN_OK && alone)
    {
        r = parse(f);
        alone = r == LITRYN_OK && !litryn_syntax_tree_diagnostic_count(f->syntax);
        r = alone ? open_groups(f) : r;
    }
    if (r == LITRYN_OK && alone)
    {
        /* One call and nothing after it: no brace of the fragment closed the wrapper. */
        const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
        litryn_syntax_node_info info = {0};
        const size_t standing = first_child(&t, litryn_syntax_tree_root(f->syntax));
        const size_t call = child_of(&t, standing, LITRYN_SYNTAX_CONSTRUCT, &info);
        alone = call != LITRYN_SYNTAX_NONE && info.length == f->bytes.length;
        const size_t body = child_of(&t, call, LITRYN_SYNTAX_CONTENT, &info);
        f->body = body;
        r = alone && body != LITRYN_SYNTAX_NONE ? parts_of(&t, body, &f->parts, &f->inner) : r;
        r = r == LITRYN_OK && alone ? names_among(&t, body, &f->names) : r;
        f->plain = r == LITRYN_OK && alone && characters(&t, body);
        /* A copy leaves comments out: source that holds one is no copy, and hides text. */
        for (size_t id = 0; alone && id < litryn_syntax_tree_node_count(f->syntax); ++id)
        {
            alone = !node(&t, id, &info) || info.kind != LITRYN_SYNTAX_COMMENT;
        }
    }
    if (r == LITRYN_OK && alone)
    {
        unwrap(f);
        r = edges(f);
        f->plain = f->plain && f->parts.length <= 1;
    }
    if (r != LITRYN_OK || !alone)
    {
        litryn_fragment_destroy(f);
        return r;
    }
    *out = f;
    return LITRYN_OK;
}

void litryn_fragment_destroy(litryn_fragment *f)
{
    if (!f)
    {
        return;
    }
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    litryn_vector_destroy(&f->bytes);
    litryn_vector_destroy(&f->parts);
    litryn_vector_destroy(&f->inner);
    litryn_vector_destroy(&f->names);
    litryn_vector_destroy(&f->opened);
    litryn_deallocate(f->allocator, f, sizeof(*f), _Alignof(litryn_fragment));
}

const unsigned char *litryn_fragment_bytes(const litryn_fragment *f, size_t *length)
{
    *length = f->length;
    return (const unsigned char *)f->bytes.data + sizeof(wrapper) - 1;
}

size_t litryn_fragment_read_from(const litryn_fragment *f, size_t at)
{
    const litryn_source_edit *const opened = f->opened.data;
    at += sizeof(wrapper) - 1;
    for (size_t i = 0; i < f->opened.length && opened[i].start < at; ++i)
    {
        const size_t past = at - opened[i].start;
        at = past < opened[i].insert_length
                 ? opened[i].start
                 : at - opened[i].insert_length + opened[i].delete_length;
    }
    return at - (sizeof(wrapper) - 1);
}

const litryn_fragment_part *litryn_fragment_parts(const litryn_fragment *f, size_t *count)
{
    *count = f->parts.length;
    return f->parts.data;
}

const litryn_fragment_part *litryn_fragment_inner(const litryn_fragment *f)
{
    return f->inner.data;
}

bool litryn_fragment_plain(const litryn_fragment *f)
{
    return f->plain;
}

void litryn_fragment_spaces(const litryn_fragment *f, bool *lead, bool *tail)
{
    *lead = f->lead;
    *tail = f->tail;
}

const litryn_fragment_name *litryn_fragment_names(const litryn_fragment *f, size_t *count)
{
    *count = f->names.length;
    return f->names.data;
}

bool litryn_fragment_calls(const litryn_fragment *f, const char *name)
{
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    litryn_syntax_node_info info;
    bool found = false;
    for (size_t id = litryn_syntax_tree_root(f->syntax); !found && node(&t, id, &info); ++id)
    {
        found = info.kind == LITRYN_SYNTAX_CONSTRUCT && named(&t, id, &name, 1);
    }
    return found;
}

litryn_result litryn_fragment_without(const litryn_fragment *f, const litryn_fragment_name *ids,
                                      size_t count, litryn_fragment **out)
{
    *out = NULL;
    size_t length = 0;
    const unsigned char *bytes = litryn_fragment_bytes(f, &length);
    litryn_vector kept = {0};
    litryn_result r = litryn_vector_init(&kept, f->allocator, 1, 1);
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= count; ++i)
    {
        const size_t to = i < count ? ids[i].option_start : length;
        if (to < at || to > length || (i < count && ids[i].option_end > length))
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        r = litryn_vector_append(&kept, bytes + at, to - at);
        at = i < count ? ids[i].option_end : to;
    }
    r = r == LITRYN_OK ? litryn_fragment_read(f->allocator, kept.data, kept.length, out) : r;
    litryn_vector_destroy(&kept);
    return r;
}

/* Where the first paragraph under `owner` ends, or a row's first cell: `end` where nothing parts
 * them. */
static size_t paragraph_end(const tree *t, size_t owner, size_t end)
{
    size_t out = end;
    for (size_t child = first_child(t, owner); out == end && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        if (!node(t, child, &info))
        {
            break;
        }
        out = info.kind == LITRYN_SYNTAX_CELL_SEPARATOR || info.kind == LITRYN_SYNTAX_BLANK_LINE
                  ? info.start
              : info.kind == LITRYN_SYNTAX_PARAGRAPH ? paragraph_end(t, child, end)
                                                     : end;
    }
    return out;
}

/* The text of the first call under `owner` that holds one, of those that start before `limit`. */
static bool first_text(const tree *t, size_t owner, size_t limit, size_t text[2])
{
    static const char *const code[] = {"table", "list", "figure", "group"};
    static const char *const row[] = {"row"};
    for (size_t child = first_child(t, owner); child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        litryn_syntax_node_info held = {0};
        if (!node(t, child, &info) || info.start >= limit)
        {
            return false;
        }
        const bool parts =
            info.kind == LITRYN_SYNTAX_PARAGRAPH || info.kind == LITRYN_SYNTAX_STANDALONE_CONSTRUCT;
        const size_t body = parts ? child
                            : info.kind == LITRYN_SYNTAX_CONSTRUCT
                                ? child_of(t, child, LITRYN_SYNTAX_CONTENT, &held)
                                : LITRYN_SYNTAX_NONE;
        if (body == LITRYN_SYNTAX_NONE)
        {
            continue;
        }
        const size_t end = parts ? limit : held.start + held.length - 1;
        if (parts || named(t, child, code, sizeof(code) / sizeof(*code)))
        {
            if (first_text(t, body, end, text))
            {
                return true;
            }
            continue;
        }
        const size_t first = paragraph_end(t, body, end);
        if (!named(t, child, row, 1) || !first_text(t, body, first, text))
        {
            unsigned char x = 0;
            for (text[0] = held.start + 1; text[0] < first && byte_at(t, text[0], &x) && blank(x);)
            {
                ++text[0];
            }
            for (text[1] = first; text[1] > text[0] && byte_at(t, text[1] - 1, &x) && blank(x);)
            {
                --text[1];
            }
        }
        return true;
    }
    return false;
}

bool litryn_fragment_first_text(const litryn_fragment *f, size_t text[2])
{
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    const size_t standing = first_child(&t, litryn_syntax_tree_root(f->syntax));
    litryn_syntax_node_info info;
    const size_t call = child_of(&t, standing, LITRYN_SYNTAX_CONSTRUCT, &info);
    const size_t body = child_of(&t, call, LITRYN_SYNTAX_CONTENT, &info);
    const bool found = first_text(&t, body, f->bytes.length, text);
    for (size_t i = 0; found && i < 2; ++i)
    {
        text[i] -= sizeof(wrapper) - 1;
    }
    return found;
}

bool litryn_fragment_goes_on(const litryn_fragment *f)
{
    static const char *const apart[] = {"table", "figure", "contents", "endnotes", "break"};
    const litryn_fragment_part *const parts = f->parts.data;
    const litryn_fragment_part *const last = f->parts.length ? parts + f->parts.length - 1 : NULL;
    if (!last || last->text)
    {
        return true;
    }
    size_t length = 0;
    const unsigned char *const name = litryn_fragment_bytes(f, &length) + last->start + 1;
    size_t n = 0;
    while (last->start + 1 + n < length && name[n] >= 'a' && name[n] <= 'z')
    {
        ++n;
    }
    return !spelled(name, n, apart, sizeof(apart) / sizeof(*apart));
}

bool litryn_fragment_data(const litryn_fragment *f, size_t at)
{
    const size_t byte = at + sizeof(wrapper) - 1;
    litryn_syntax_node_info info = {0};
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    for (size_t id = litryn_syntax_tree_root(f->syntax);
         node(&t, id, &info) && info.kind != LITRYN_SYNTAX_LITERAL_PAYLOAD &&
         info.kind != LITRYN_SYNTAX_STRING;)
    {
        id = litryn_syntax_child_reaching(f->syntax, id, byte + 1);
    }
    return (info.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD || info.kind == LITRYN_SYNTAX_STRING) &&
           info.start <= byte && byte < info.start + info.length;
}

bool litryn_fragment_ends_bare(const unsigned char *text, size_t length)
{
    size_t k = length;
    while (k && (((text[k - 1] | 32) >= 'a' && (text[k - 1] | 32) <= 'z') ||
                 (text[k - 1] >= '0' && text[k - 1] <= '9') || text[k - 1] == '-'))
    {
        --k;
    }
    size_t slashes = 0;
    while (slashes < k && text[k - 1 - slashes] == '\\')
    {
        ++slashes;
    }
    /* A name starts with a letter: `\\-` is none. */
    return k < length && slashes % 2 == 1 && (text[k] | 32) >= 'a' && (text[k] | 32) <= 'z';
}

/* The bytes of a wrapper that go: its opening and its closer. */
typedef struct cut
{
    size_t start, end;
} cut;

/* The openings and closers under `id` of the wrappers `around` holds, in order, at the wrapped
 * source's offsets. A wrapper it does not hold keeps what stands in it, but those that set no value
 * let what is in force through. */
static litryn_result cuts_under(const tree *t, const unsigned char *bytes, size_t id, size_t end,
                                const litryn_fragment_opening *around, size_t count,
                                litryn_vector *out)
{
    litryn_result r = LITRYN_OK;
    for (size_t child = first_child(t, id); r == LITRYN_OK && child != LITRYN_SYNTAX_NONE;
         child = next_sibling(t, child))
    {
        litryn_syntax_node_info info;
        if (!node(t, child, &info))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool simple =
            info.kind == LITRYN_SYNTAX_STRONG || info.kind == LITRYN_SYNTAX_EMPHASIS ||
            info.kind == LITRYN_SYNTAX_STRIKE || info.kind == LITRYN_SYNTAX_UNDERLINE;
        const size_t stop = info.start + info.length;
        size_t opening = 0;
        for (size_t i = 0; !opening && i < count; ++i)
        {
            opening = around[i].length < info.length &&
                              !memcmp(bytes + info.start, around[i].bytes, around[i].length)
                          ? around[i].length
                          : 0;
        }
        /* A bare name at its end is ended by its closer, but at the text's own end by the paste. */
        if (opening && stop != end &&
            litryn_fragment_ends_bare(bytes + info.start + opening, info.length - opening - 1))
        {
            opening = 0;
        }
        const cut open = {info.start, info.start + opening};
        const cut close = {stop - 1, stop};
        r = opening ? litryn_vector_append(out, &open, 1) : r;
        size_t inner = child;
        litryn_syntax_node_info body;
        if (info.kind == LITRYN_SYNTAX_CONSTRUCT)
        {
            inner = opening ? child_of(t, child, LITRYN_SYNTAX_CONTENT, &body) : LITRYN_SYNTAX_NONE;
        }
        if (r == LITRYN_OK && inner != LITRYN_SYNTAX_NONE &&
            (opening || simple || info.kind == LITRYN_SYNTAX_PARAGRAPH))
        {
            r = cuts_under(t, bytes, inner, end, around, count, out);
        }
        r = r == LITRYN_OK && opening ? litryn_vector_append(out, &close, 1) : r;
    }
    return r;
}

litryn_result litryn_fragment_text(const litryn_fragment *f, const litryn_fragment_part *part,
                                   const litryn_fragment_opening *around, size_t count,
                                   litryn_vector *out, size_t *after)
{
    const size_t by = sizeof(wrapper) - 1;
    const unsigned char *bytes = f->bytes.data;
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    litryn_vector cuts = {0};
    litryn_result r = litryn_vector_init(&cuts, f->allocator, sizeof(cut), _Alignof(cut));
    /* The deepest node holding the part's text among its children. */
    size_t owner = litryn_syntax_tree_root(f->syntax);
    for (size_t id = owner; count && id < litryn_syntax_tree_node_count(f->syntax); ++id)
    {
        litryn_syntax_node_info info;
        if (node(&t, id, &info) &&
            (info.kind == LITRYN_SYNTAX_CONTENT || info.kind == LITRYN_SYNTAX_PARAGRAPH) &&
            info.start <= part->text_start + by && info.start + info.length >= part->text_end + by)
        {
            owner = id;
        }
    }
    r = r == LITRYN_OK && count
            ? cuts_under(&t, bytes, owner, part->text_end + by, around, count, &cuts)
            : r;
    const cut *gone = cuts.data;
    size_t at = part->text_start + by;
    const size_t end = part->text_end + by;
    const size_t caret = part->caret + by;
    *after = 0;
    for (size_t i = 0; r == LITRYN_OK && i <= cuts.length; ++i)
    {
        if (i < cuts.length && (gone[i].start < at || gone[i].end > end))
        {
            continue; /* Another paragraph's of the same body. */
        }
        const size_t to = i < cuts.length ? gone[i].start : end;
        r = litryn_vector_append(out, bytes + at, to - at);
        *after += to > caret ? to - (at > caret ? at : caret) : 0;
        at = i < cuts.length ? gone[i].end : end;
    }
    litryn_vector_destroy(&cuts);
    return r;
}

/* Each paragraph ends at U+2029 in the paste's plain text. The tab after an
 * item's marker separates two display paragraphs on the same line. The first
 * selected line starts in the item's text, beyond any generated marker. */
static litryn_result put_line(litryn_vector *bytes, bool first, const unsigned char *source,
                              const litryn_fragment_part *part, const unsigned char *text,
                              size_t length)
{
    const unsigned char *start = source + part->text_start;
    const size_t size = part->text_end - part->text_start;
    const unsigned char *tab = !first && part->list && length ? memchr(text, '\t', length) : NULL;
    const size_t marker = tab ? (size_t)(tab - text) : 0;
    litryn_result r = LITRYN_OK;
    if (!first)
    {
        const unsigned char *next = marker || !part->text ? text : start;
        const size_t n = marker ? marker : part->text ? size : length;
        const bool end = n && litryn_edit_name_needs_end(next[0], n > 1 ? next[1] : -1);
        static const char line[] = "\\newline" LITRYN_EDIT_NAME_END;
        r = litryn_vector_append(bytes, line, end ? sizeof(line) - 1 : sizeof("\\newline") - 1);
    }
    r = r == LITRYN_OK && marker
            ? litryn_general_encode_typed(bytes, text, marker, false, false, true)
            : r;
    r = r == LITRYN_OK && marker ? litryn_vector_append(bytes, " ", 1) : r;
    if (r != LITRYN_OK || part->text)
    {
        return r == LITRYN_OK ? litryn_vector_append(bytes, start, size) : r;
    }
    const size_t skip = tab ? marker + 1 : 0;
    return length > skip
               ? litryn_general_encode_typed(bytes, text + skip, length - skip, true, true, true)
               : LITRYN_OK;
}

litryn_result litryn_fragment_lines(const litryn_fragment *f, const void *text, size_t length,
                                    litryn_fragment **out)
{
    *out = NULL;
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    litryn_vector parts = {0};
    litryn_vector bytes = {0};
    litryn_result r = litryn_vector_init(&parts, f->allocator, sizeof(litryn_fragment_part),
                                         _Alignof(litryn_fragment_part));
    r = r == LITRYN_OK ? litryn_vector_init(&bytes, f->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? divide(&t, f->body, &parts, NULL, LINES) : r;
    const litryn_fragment_part *part = parts.data;
    const unsigned char *plain = text;
    size_t at = 0;
    bool fits = parts.length != 0;
    r = r == LITRYN_OK && f->lead ? litryn_vector_append(&bytes, " ", 1) : r;
    for (size_t i = 0; r == LITRYN_OK && fits && i < parts.length; ++i)
    {
        fits = part[i].in_line;
        const unsigned char *source = f->bytes.data;
        size_t lines = 1;
        for (size_t j = part[i].start; !part[i].text && part[i].code && j < part[i].end; ++j)
        {
            lines += source[j] == '\n';
        }
        for (size_t line = 0; r == LITRYN_OK && fits && line < lines; ++line)
        {
            size_t end = at;
            while (end < length && !litryn_edit_break_at(plain, length, end))
            {
                ++end;
            }
            const bool last = i + 1 == parts.length && line + 1 == lines;
            fits = (end == length) == last && (part[i].text || part[i].code || at == end);
            if (fits)
            {
                r = put_line(&bytes, i == 0 && !line, source, &part[i], plain ? plain + at : NULL,
                             end - at);
                at = end < length ? end + sizeof(LITRYN_EDIT_PARAGRAPH_BREAK) - 1 : end;
            }
        }
    }
    r = r == LITRYN_OK && f->tail ? litryn_vector_append(&bytes, " ", 1) : r;
    r = r == LITRYN_OK && fits ? litryn_fragment_read(f->allocator, bytes.data, bytes.length, out)
                               : r;
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&parts);
    return r;
}

enum
{
    OMIT = 3
};

/* The option exactly at a diagnosed name, including its separator. Other
 * options on the same command stay. */
static bool omit_option(const tree *t, size_t id, const char *name, bool subject,
                        unsigned char *marks, unsigned char missing)
{
    const size_t by = sizeof(wrapper) - 1;
    litryn_fragment_name option = {0};
    if (!subject_of(t, id, name, subject, LITRYN_SYNTAX_SYMBOL, &option) ||
        marks[option.start - by] != missing)
    {
        return false;
    }
    memset(marks + option.option_start - by, OMIT, option.option_end - option.option_start);
    return true;
}

/* Once a \format or \color has no appearance left, keep its text alone.
 * A structural command, including a \block, keeps its body and its role. */
static bool omit_at(const tree *t, size_t id, const litryn_syntax_node_info *call,
                    const unsigned char *bytes, unsigned char *marks)
{
    const size_t by = sizeof(wrapper) - 1;
    unsigned char name[FRAGMENT_NAME + 1];
    litryn_syntax_node_info info;
    const size_t length = command_name(t, id, name, &info);
    name[length] = 0;
    const char *word = (const char *)name;
    const bool format = !strcmp(word, "format");
    const bool color = !strcmp(word, "color");
    const bool style = format || !strcmp(word, "block");
    const bool omit_style =
        omit_option(t, id, "style", style, marks, LITRYN_FRAGMENT_MISSING_STYLE);
    const bool omit_color = (style || color) && omit_option(t, id, "color", color, marks,
                                                            LITRYN_FRAGMENT_MISSING_COLOR);
    if (!omit_style && !omit_color)
    {
        return false;
    }
    if (!format && !color)
    {
        return true;
    }
    litryn_syntax_node_info body;
    if (child_of(t, id, LITRYN_SYNTAX_CONTENT, &body) == LITRYN_SYNTAX_NONE || body.length < 2 ||
        body.start + body.length != call->start + call->length ||
        child_of(t, id, LITRYN_SYNTAX_ARGUMENTS, &info) == LITRYN_SYNTAX_NONE)
    {
        return true;
    }
    for (size_t i = info.start - by + 1; i + 1 < info.start + info.length - by; ++i)
    {
        if (marks[i] != OMIT && !blank(bytes[i]) && bytes[i] != ',')
        {
            return true;
        }
    }
    memset(marks + call->start - by, OMIT, body.start + 1 - call->start);
    marks[body.start + body.length - by - 1] = OMIT;
    return true;
}

litryn_result litryn_fragment_omit_appearance(const litryn_fragment *f, unsigned char *marks,
                                              litryn_fragment **out)
{
    *out = NULL;
    size_t length = 0;
    const unsigned char *bytes = litryn_fragment_bytes(f, &length);
    const tree t = {f->source, f->syntax, litryn_source_revision(f->source)};
    bool changed = false;
    for (size_t id = 0; id < litryn_syntax_tree_node_count(f->syntax); ++id)
    {
        litryn_syntax_node_info info;
        if (node(&t, id, &info) && info.kind == LITRYN_SYNTAX_CONSTRUCT &&
            info.start >= sizeof(wrapper) - 1 && omit_at(&t, id, &info, bytes, marks))
        {
            changed = true;
        }
    }
    if (!changed)
    {
        return LITRYN_OK;
    }
    litryn_vector kept = {0};
    litryn_result r = litryn_vector_init(&kept, f->allocator, 1, 1);
    size_t previous = 0;
    for (size_t at = 0; r == LITRYN_OK && at < length;)
    {
        if (marks[at] == OMIT)
        {
            ++at;
            continue;
        }
        const size_t first = at;
        while (at < length && marks[at] != OMIT)
        {
            ++at;
        }
        /* An atom at a brace may be followed directly by a word now. */
        if (kept.length &&
            litryn_edit_name_needs_end(bytes[first], first + 1 < at ? bytes[first + 1] : -1) &&
            litryn_fragment_ends_bare((const unsigned char *)kept.data + previous,
                                      kept.length - previous))
        {
            r = litryn_vector_append(&kept, LITRYN_EDIT_NAME_END, sizeof(LITRYN_EDIT_NAME_END) - 1);
        }
        previous = kept.length;
        r = r == LITRYN_OK ? litryn_vector_append(&kept, bytes + first, at - first) : r;
    }
    r = r == LITRYN_OK && kept.length && kept.length < length
            ? litryn_fragment_read(f->allocator, kept.data, kept.length, out)
            : r;
    litryn_vector_destroy(&kept);
    return r;
}
