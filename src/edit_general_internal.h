#ifndef LITRYN_EDIT_GENERAL_INTERNAL_H
#define LITRYN_EDIT_GENERAL_INTERNAL_H

#include "edit_general.h"
#include "litryn/syntax.h"
#include "syntax_internal.h"
#include <string.h>

/* What the parts of the general edit share: the planning of its edits (edit_general.c) and the
 * questions about places of the source (edit_general_places.c), both by the commands a place
 * stands in, read from the syntax tree. */

enum
{
    GENERAL_DEPTH = 64, /* Scopes nested deeper than this are not rewritten. */
    GENERAL_NAME = 16,  /* A command name read to classify it; longer names are blocks. */
};

/* How a scope's body takes part in a rewrite. INLINE closes after the kept start and opens again
 * before the kept end; BLOCK is a paragraph's kind (or holds paragraphs); LITERAL is \\verb's
 * literal body, closed and opened again as INLINE is; VERBATIM is `\\verbatim`'s or
 * `\\equation`'s, a block whose body is one paragraph of literal text; TABLE, ROW and CELL keep
 * their own edits. Any other command with a literal group for its body (`\\heading[[…]]`) has
 * its name's kind, its `literal` set. */
typedef enum scope_kind
{
    SCOPE_INLINE,
    SCOPE_LITERAL,
    SCOPE_BLOCK,
    SCOPE_VERBATIM,
    SCOPE_TABLE,
    SCOPE_ROW,
    SCOPE_CELL
} scope_kind;

/* A command or wrapper whose body holds a position: its header [start, open_end), its body
 * [open_end, close_start) and its closer [close_start, end). `body` is the node whose children
 * are the body's. */
typedef struct scope
{
    size_t node, body;
    size_t start, open_end, close_start, end;
    scope_kind kind;
    bool single;  /* A heading: Enter splits it in two. */
    bool caption; /* A figure's or a table's caption, which holds one paragraph. */
    bool item;    /* A list's item: Enter makes its rest the next item. */
    bool line;    /* Its empty body is one empty line of its own kind (LANGUAGE "Empty blocks"). */
    bool flow;    /* A heading, `\block` or `\quote`: a paragraph, or paragraphs, of its text. */
    bool note;    /* A footnote's or endnote's text, a story of its own. */
    bool literal; /* Its body is literal text: a literal group, or a brace-literal body. */
    bool maths;   /* An `\\equation`'s: its literal body is maths, which takes no text. */
} scope;

typedef struct scope_path
{
    scope at[GENERAL_DEPTH];
    const char *margin; /* The binding enclosing a margin story in the check. */
    size_t depth;
    bool overflow;
} scope_path;

typedef struct general_context
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_u64 revision;
    const litryn_syntax_tree *syntax;
    size_t length;
    const litryn_vector *free; /* litryn_authored_origin, in order: objects standing free. */
    const bool *hides;         /* litryn_general_edit_shown's, NULL where the bytes say. */
} general_context;

/* The source from `start` to `end`. */
typedef struct span
{
    size_t start, end;
} span;

static inline litryn_result node(const general_context *c, size_t id, litryn_syntax_node_info *out)
{
    return litryn_syntax_tree_node(c->syntax, id, out);
}

static inline size_t first_child(const general_context *c, size_t id)
{
    size_t child = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_first_child(c->syntax, id, &child) == LITRYN_OK ? child
                                                                              : LITRYN_SYNTAX_NONE;
}

static inline size_t next_sibling(const general_context *c, size_t id)
{
    size_t next = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_next_sibling(c->syntax, id, &next) == LITRYN_OK ? next
                                                                              : LITRYN_SYNTAX_NONE;
}

/* The first child of `id` that ends at or after `at`, where a walk over the children at a place or
 * in a range begins: those before it, as many as the text before it has, are not read. */
static inline size_t child_reaching(const general_context *c, size_t id, size_t at)
{
    return litryn_syntax_child_reaching(c->syntax, id, at);
}

static inline bool byte_at(const general_context *c, size_t at, unsigned char *out)
{
    return at < c->length && litryn_source_copy(c->source, c->revision, at, 1, out) == LITRYN_OK;
}

static inline bool blank(unsigned char b)
{
    return b == ' ' || b == '\t' || b == '\n' || b == '\r';
}

static inline bool name_is(const char *name, size_t length, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (strlen(names[i]) == length && !memcmp(names[i], name, length))
        {
            return true;
        }
    }
    return false;
}

/* Whether [from, to) holds only blank bytes. */
static inline bool blank_between(const general_context *c, size_t from, size_t to)
{
    unsigned char b;
    for (size_t i = from; i < to; ++i)
    {
        if (!byte_at(c, i, &b) || !blank(b))
        {
            return false;
        }
    }
    return true;
}

/* `at`, or where the first of the objects standing free right before it starts, only blank bytes
 * between: they take no room, so what stands at `at` starts its paragraph where they do. */
static inline size_t before_free(const general_context *c, size_t at)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    for (size_t i = free ? c->free->length : 0; i > 0; --i)
    {
        const size_t end = free[i - 1].start + free[i - 1].length;
        at = end <= at && blank_between(c, end, at) ? free[i - 1].start : at;
    }
    return at;
}

/* Whether [from, to), its line's ending aside, lies in an object standing free. */
static inline bool in_free(const general_context *c, size_t from, size_t to)
{
    const litryn_authored_origin *const free = c->free ? c->free->data : NULL;
    bool in = false;
    for (size_t i = 0; free && !in && i < c->free->length; ++i)
    {
        const size_t end = free[i].start + free[i].length;
        in = free[i].start <= from && from < end && blank_between(c, end, to);
    }
    return in;
}

static inline size_t skip_blank(const general_context *c, size_t at, size_t limit)
{
    unsigned char b;
    while (at < limit && byte_at(c, at, &b) && blank(b))
    {
        ++at;
    }
    return at;
}

/* Before the spaces and tabs that end at `at`. */
static inline size_t line_start(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (at && byte_at(c, at - 1, &x) && (x == ' ' || x == '\t'))
    {
        --at;
    }
    return at;
}

/* Past the spaces and tabs from `at`, and past the line ending after them. */
static inline size_t line_end(const general_context *c, size_t at)
{
    unsigned char x = 0;
    while (byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    at += byte_at(c, at, &x) && x == '\r' && byte_at(c, at + 1, &x) && x == '\n';
    return at + (byte_at(c, at, &x) && (x == '\n' || x == '\r'));
}

/* The name of a command node, up to GENERAL_NAME bytes; 0 for none or a longer one. */
size_t litryn_general_command_name(const general_context *c, size_t id, char name[GENERAL_NAME]);

/* Whether `id` is a scope, and its parts. */
bool litryn_general_scope_of(const general_context *c, size_t id,
                             const litryn_syntax_node_info *info, scope *out);

/* The scopes `at` stands in, from the document's own inwards. */
litryn_result litryn_general_path_of(const general_context *c, size_t at, scope_path *out);

/* Where the paragraph holding `at` ends, in the body `content` holds it in: past the last
 * text, wrapper or call before a blank line, a block, a cell's edge or the body's end, its
 * trailing spaces left out. */
litryn_result litryn_general_paragraph_end(const general_context *c, size_t content, size_t at,
                                           size_t *out);

/* Whether the bytes just before `at` end a bare command's name, which a following name
 * character, option list, body or literal group would extend or attach to. */
bool litryn_general_bare_command_before(const general_context *c, size_t at);

/* The words of the command `id`'s body written as a literal group, `child` then: false for another
 * child, and for code's and maths', which are no text of prose. */
bool litryn_general_group_words(const general_context *c, size_t id,
                                litryn_syntax_node_info *child);

/* Whether a comment holds the source at `at`: its start and its end. */
bool litryn_general_comment_at(const general_context *c, size_t at, size_t comment[2]);

/* Whether [from, to) holds nothing but spaces, line endings and comments, whose lines are *notes,
 * from the first's start to the last's line ending, empty where there are none. */
bool litryn_general_notes_alone(const general_context *c, size_t from, size_t to, span *notes);

/* The empty line below the comments that are all `body` holds once [start, end), the rest of it,
 * goes: where it stands in the source as it is, SIZE_MAX where the body holds more or no comment.
 */
size_t litryn_general_noted_line(const general_context *c, const scope *body, size_t start,
                                 size_t end);

/* Whether `at` ends a paragraph of the body closing at `close`, as paragraph_left. */
bool litryn_general_paragraph_right(const general_context *c, size_t close, size_t at,
                                    size_t *right);

/* Whether the call `id` is part of the text it stands in: a text atom (`\\blankline`, `\\break`,
 * `\\space`…), an inline scope, a `\\verb`, a field or a note's mark. Any other is a thing of its
 * own. */
bool litryn_general_inline_call(const general_context *c, size_t id);

#endif
