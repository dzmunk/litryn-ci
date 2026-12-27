#ifndef LITRYN_EDIT_GENERAL_INTERNAL_H
#define LITRYN_EDIT_GENERAL_INTERNAL_H

#include "edit_general.h"
#include "litryn/syntax.h"
#include "syntax_internal.h"
#include <string.h>

/* What the parts of the general edit share: the planning of its edits (edit_general.c), the copy of
 * a selection (edit_general_copy.c), the questions about places of the source
 * (edit_general_places.c) and what is written round its paragraphs (edit_general_paragraphs.c), all
 * by the commands a place stands in, read from the syntax tree. */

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
    bool title;   /* A `\title` or an `\author`: Enter at an end of its text leaves it. */
    bool line;    /* Its empty body is one empty line of its own kind (LANGUAGE "Empty blocks"). */
    bool flow;    /* A heading, title, author, `\block` or `\quote`: paragraphs of its text. */
    bool note;    /* A footnote's or endnote's text, a story of its own. */
    bool literal; /* Its body is literal text: a literal group, or a brace-literal body. */
    bool maths;   /* An `\\equation`'s: its literal body is maths, which takes no text. */
} scope;

typedef struct scope_path
{
    scope at[GENERAL_DEPTH];
    size_t depth;
    bool margin; /* The outermost is a header's or a footer's body, a story of its own. */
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
    size_t kept[2];            /* litryn_general_edit_shown's. */
    bool past_kept, selected, from_before;
} general_context;

/* The context of a question about the source as it stands. */
static inline litryn_result litryn_general_context_of(const litryn_source *source,
                                                      litryn_u64 revision,
                                                      const litryn_syntax_tree *syntax,
                                                      general_context *c)
{
    if (litryn_source_revision(source) != revision ||
        litryn_syntax_tree_source_revision(syntax) != revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    *c = (general_context){.source = source,
                           .revision = revision,
                           .syntax = syntax,
                           .length = litryn_source_length(source)};
    return LITRYN_OK;
}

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

/* A format with a syntax kind of its own; the other commands are constructs. */
static inline bool is_wrapper(const litryn_syntax_node_info *info)
{
    return info->kind == LITRYN_SYNTAX_STRONG || info->kind == LITRYN_SYNTAX_EMPHASIS ||
           info->kind == LITRYN_SYNTAX_STRIKE || info->kind == LITRYN_SYNTAX_UNDERLINE ||
           info->kind == LITRYN_SYNTAX_SUPERSCRIPT || info->kind == LITRYN_SYNTAX_SUBSCRIPT;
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

/* Appends the source [from, to) to `v`. */
static inline litryn_result append_source(const general_context *c, litryn_vector *v, size_t from,
                                          size_t to)
{
    if (to <= from)
    {
        return LITRYN_OK;
    }
    const size_t at = v->length;
    litryn_result r = litryn_vector_reserve(v, at + (to - from));
    if (r == LITRYN_OK)
    {
        r = litryn_source_copy(c->source, c->revision, from, to - from,
                               (unsigned char *)v->data + at);
    }
    if (r == LITRYN_OK)
    {
        v->length = at + (to - from);
    }
    return r;
}

static inline litryn_result append(litryn_vector *v, const void *bytes, size_t length)
{
    return litryn_vector_append(v, bytes, length);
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

/* How many scopes hold both ends of a range; none where a note's text holds one of them alone,
 * which is a text of its own that no range leaves (EDITING "Ranges across targets"). */
size_t litryn_general_scopes_common(const scope_path *pa, const scope_path *pb);

/* A `\\verb` whose text changes: whether its delimiters would no longer read the text back
 * (braces that do not balance, a group's closer in it), and then the literal group's that do. */
typedef struct respelling
{
    size_t open, close_end; /* Its opener's start and its closer's end. */
    size_t level;
    bool needed;
} respelling;

/* The scope `s` closed after what it keeps of the source up to `kept`, a respelled `\\verb` with
 * its new delimiter: on a line of its own where it is written so, but behind text that is all on
 * its opener's line, or, `next` where the closer stands right behind that text, ends a line. The
 * empty line a listing is left to end with is one of it, which another ends where its closer stood
 * on that line. */
litryn_result litryn_general_close_scope(const general_context *c, const scope *s,
                                         const respelling *spelled, size_t kept, bool next,
                                         litryn_vector *out);

/* The scope `s` opened again before what it keeps; `line`, with the line ending that sets its text
 * on a line of its own. */
litryn_result litryn_general_open_scope(const general_context *c, const scope *s,
                                        const respelling *spelled, bool line, litryn_vector *out);

/* How the innermost scope of `path` is spelled round the text it keeps, [from, to) and `typed`:
 * *out is NULL when as it is written. */
litryn_result litryn_general_kept_spelling(const general_context *c, const scope_path *path,
                                           size_t common, size_t from, size_t to,
                                           const unsigned char *typed, size_t length,
                                           respelling *spelled, const respelling **out);

/* A scope's header written again before what it keeps from `at`: a block's with the line ending
 * that sets its text on a line of its own, a `\\verbatim`'s with its opener's and the indentation
 * of `at`'s line, so its lines keep the indentation they share. */
litryn_result litryn_general_reopen_scope(const general_context *c, const scope *s, size_t at,
                                          litryn_vector *out);

/* How a call stands in the text it is written in (LANGUAGE "Anchored objects", "Blocks inside a
 * paragraph"). */
typedef enum call_stand
{
    CALL_IN_LINE, /* In its line, as a word does. */
    CALL_BESIDE,  /* Taking no room there: a margin note, an object standing free, a page. */
    CALL_APART    /* On lines of its own: the paragraph before it ends there. */
} call_stand;

/* That of the node `id`; CALL_IN_LINE for one that is no call. */
call_stand litryn_general_call_stand(const general_context *c, size_t id,
                                     const litryn_syntax_node_info *info);

/* Whether `id` is an object standing free (`anchor: free`). */
bool litryn_general_stands_free(const general_context *c, size_t id,
                                const litryn_syntax_node_info *info);

/* Whether the part `id` of a body, or of a line of its own there, ends the paragraph beside it. */
bool litryn_general_paragraph_stop(const general_context *c, size_t id,
                                   const litryn_syntax_node_info *info);

/* Whether the paragraph a call standing apart is written in goes on past it (LANGUAGE "Blocks
 * inside a paragraph"). */
bool litryn_general_among_lines(const general_context *c, size_t call);

/* A walk over a body's parts one after another, those of its paragraphs and of the calls alone on
 * their lines among them: a paragraph's text goes on past such a line. */
typedef struct part_walk
{
    size_t id;                    /* The part; LITRYN_SYNTAX_NONE past the last. */
    size_t holder;                /* The body's child that holds it, if one does. */
    litryn_syntax_node_info info; /* The part's. */
    bool after;                   /* Whether the walk goes on to what comes after. */
} part_walk;

/* Begins at the part of the body `body` beside the place `at`, after it or before it. */
part_walk litryn_general_part_beside(const general_context *c, size_t body, size_t at, bool after);
void litryn_general_part_next(const general_context *c, part_walk *w);

/* Where the paragraph holding the place `at` of the body `body` ends (`after`), or begins: past its
 * last text, wrapper or call there, its trailing spaces left out, or before its first, those that
 * take no room before its text left out. `at` itself where nothing of it stands there. */
size_t litryn_general_paragraph_edge(const general_context *c, size_t body, size_t at, bool after);

/* Where the first `\\figure` of the text [at, to) of the body `body` stands, else `to`: a heading
 * and a caption, which take words and the objects among them, hold none, wherever it is anchored.
 */
size_t litryn_general_before_figure(const general_context *c, size_t body, size_t at, size_t to);

/* The spaces and tabs that start the line the text at `at` goes on, `level` scopes of `p` deep: its
 * own line, or that of the outermost command there that it stands in. A line that starts in a
 * command which ends on it goes on from the one that command starts on. */
span litryn_general_level_indent(const general_context *c, const scope_path *p, size_t level,
                                 size_t at);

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

/* Past the empty paragraph's marker starting at `at`, *past; `at` itself where none does. */
litryn_result litryn_general_past_marker(const general_context *c, size_t at, size_t *past);

/* litryn_general_edit_vacant's answer for the body of `s`, in which `at` stands. */
litryn_result litryn_general_vacant_line(const general_context *c, const scope *body, size_t at,
                                         bool shapes, size_t *place, bool *own);

/* Whether the call `id` is part of the text it stands in: a text atom (`\\blankline`, `\\break`,
 * `\\space`…), an inline scope, a `\\verb`, a field or a note's mark. Any other is a thing of its
 * own. */
bool litryn_general_inline_call(const general_context *c, size_t id);

#endif
