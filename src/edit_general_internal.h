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
    bool past_kept, selected, from_before, call_blank, occupied;
    size_t call;
    litryn_general_reads *reads; /* A capture's allowance, NULL for an edit. */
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

/* A plan: its edits, their bytes and the caret after them. */
struct litryn_general_edit
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_u64 revision;
    litryn_vector edits;   /* litryn_source_edit, insert pointing into `bytes` */
    litryn_vector offsets; /* size_t: each edit's insert offset in `bytes` */
    litryn_vector bytes;
    litryn_authored_edit_post_selection post;
    /* The kept comments' bytes in `bytes`, written at a line's start by design. */
    size_t comment_start, comment_end;
    size_t begins; /* One past where in `bytes` a line of the source goes on empty; 0 for none. */
    /* size_t: where in `bytes` the name end of each atom the plan writes stands, dropped where
     * nothing would continue the name (end_atoms); retained source is never among them. */
    litryn_vector atoms;
    const char *ending; /* The document's line ending. */
    bool goes_on;       /* A deletion's caret has more text of its paragraph after it. */
    bool pasted;        /* What goes in is copied source. */
    bool code;          /* It writes in one code alone, whose text is its bytes. */
    size_t shed[2][2];  /* Its first and last block's header, where the text joins without it. */
};

/* An edit of a plan before it is made: what goes, and what of the plan's bytes stands for it. */
typedef struct planned_edit
{
    size_t start, end, offset, length;
} planned_edit;

/* How many of the first `depth` scopes of `path` stand round the paragraph there: all but the
 * inline commands and literal groups innermost. */
static inline size_t paragraph_scopes(const scope_path *path, size_t depth)
{
    while (depth &&
           (path->at[depth - 1].kind == SCOPE_INLINE || path->at[depth - 1].kind == SCOPE_LITERAL))
    {
        --depth;
    }
    return depth;
}

static inline litryn_result node_with_next(const general_context *c, size_t id,
                                           litryn_syntax_node_info *out, size_t *next)
{
    if (c->reads)
    {
        if (c->reads->work->syntax_records_inspected >= c->reads->records)
        {
            c->reads->limited = true;
            return LITRYN_ERROR_LIMIT;
        }
        ++c->reads->work->syntax_records_inspected;
    }
    return litryn_syntax_read_node(c->syntax, id, out, next, false);
}

static inline litryn_result node(const general_context *c, size_t id, litryn_syntax_node_info *out)
{
    return node_with_next(c, id, out, NULL);
}

static inline size_t first_child(const general_context *c, size_t id)
{
    size_t child = LITRYN_SYNTAX_NONE;
    return litryn_syntax_tree_first_child(c->syntax, id, &child) == LITRYN_OK ? child
                                                                              : LITRYN_SYNTAX_NONE;
}

static inline size_t last_child(const general_context *c, size_t id)
{
    return litryn_syntax_last_child(c->syntax, id);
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

static inline litryn_result read_bytes(const general_context *c, size_t at, size_t length,
                                       void *out)
{
    if (c->reads)
    {
        litryn_authored_edit_measurement *work = c->reads->work;
        if (length > c->reads->bytes - work->context_bytes_inspected)
        {
            c->reads->limited = true;
            return LITRYN_ERROR_LIMIT;
        }
        work->context_bytes_inspected += length;
    }
    return litryn_source_copy(c->source, c->revision, at, length, out);
}

static inline bool byte_at(const general_context *c, size_t at, unsigned char *out)
{
    return at < c->length && read_bytes(c, at, 1, out) == LITRYN_OK;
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

/* Past the spaces and tabs from `at`, up to `limit`. */
static inline size_t spaces_end(const general_context *c, size_t at, size_t limit)
{
    unsigned char x = 0;
    while (at < limit && byte_at(c, at, &x) && (x == ' ' || x == '\t'))
    {
        ++at;
    }
    return at;
}

/* What stands past the indentation `line` on the line that starts at `at`, `end` where that is not
 * set in as far. */
static inline size_t past_indentation(const general_context *c, span line, size_t at, size_t end)
{
    unsigned char x = 0;
    unsigned char y = 0;
    for (; line.start < line.end; ++line.start, ++at)
    {
        if (at >= end || !byte_at(c, at, &x) || !byte_at(c, line.start, &y) || x != y)
        {
            return end;
        }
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

static inline litryn_result append(litryn_vector *v, const void *data, size_t length)
{
    return litryn_vector_append(v, data, length);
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

/* Where the line that holds `at` starts, `from` for one that starts before that. An edit asks for
 * it, no capture, whose reads are counted. */
static inline size_t line_begin(const general_context *c, size_t from, size_t at)
{
    size_t begin;
    const litryn_result r = litryn_form_line_begin(c->source, c->revision, from, at, &begin);
    return r == LITRYN_OK ? begin : at;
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

/* Whether the body of `s` holds parts, not text: code, where a comment opens anywhere on its line.
 */
bool litryn_general_holds_parts(const general_context *c, const scope *s);

/* The value written for the option `name` of the command `id`, the first where it is written twice:
 * LITRYN_SYNTAX_NONE for none. */
size_t litryn_general_option_value(const general_context *c, size_t id, const char *name);

/* Whether `id` is a scope, and its parts. */
bool litryn_general_scope_of(const general_context *c, size_t id,
                             const litryn_syntax_node_info *info, scope *out);

/* The scopes `at` stands in, from the document's own inwards. */
litryn_result litryn_general_path_of(const general_context *c, size_t at, scope_path *out);

/* How many scopes hold both ends of a range; none where a note's text holds one of them alone,
 * which is a text of its own that no range leaves (EDITING "Ranges across targets"). */
size_t litryn_general_scopes_common(const scope_path *pa, const scope_path *pb);

/* Same paragraph using the already checked scope paths at the ends. */
bool litryn_general_same_paragraph(const general_context *c, const scope_path *pa,
                                   const scope_path *pb, size_t a, size_t b);

/* A `\\verb` whose text changes: whether its delimiters would no longer read the text back
 * (braces that do not balance, a group's closer in it), and then those that do. */
typedef struct respelling
{
    size_t open, open_end;   /* Its opener, */
    size_t close, close_end; /* and its closer. */
    size_t level;            /* How many `=` its group has, or LITRYN_LITERAL_BRACES. */
    bool needed;             /* Its delimiter changes. */
    const char *add_open;    /* The line ending to add after the opener, or NULL. */
    const char *add_close;   /* The line ending to add before the closer, or NULL. */
} respelling;

/* The typed lines of a listing take its shared indentation when they hold text. The first
 * takes it if lead, and the last holds the text of the join too if more. */
litryn_result litryn_general_listing_append(litryn_vector *out, const unsigned char *text,
                                            size_t length, const unsigned char *indent,
                                            size_t width, bool lead, bool more, const char *ending);

/* Text from *at to the end of a listing, taking along the indentation there if needed.
 * Append the new bytes, restoring the indentation before
 * each new line, including in the `tail` that the join moves into it, if any. Its new
 * delimiters are those that hold all the text it will have. */
litryn_result litryn_general_listing_paste(const general_context *c, const scope *s, size_t *at,
                                           const unsigned char *text, size_t length,
                                           const char *ending, litryn_vector *tail,
                                           litryn_vector *bytes, respelling *spelled,
                                           const respelling **out);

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

/* Delimiters that hold the new payload. For a whole payload, keep its first and last
 * lines apart from the delimiters with the given ending. A split supplies NULL and
 * handles those lines as it parts them. */
litryn_result litryn_general_respelled(const general_context *c, const scope *s,
                                       const unsigned char *text, size_t length, const char *ending,
                                       respelling *out);

/* How the innermost scope of `path` is spelled round the text it keeps, [from, to) and `typed`:
 * *out is NULL when as it is written. */
litryn_result litryn_general_kept_spelling(const general_context *c, const scope_path *path,
                                           size_t common, size_t from, size_t to,
                                           const unsigned char *typed, size_t length,
                                           respelling *spelled, const respelling **out);

/* The one code that two become, the first's text up to `a`, `typed` and the second's from `b`:
 * out[0] is the first's opener and out[1] the second's closer, NULL where they stay. The plainer of
 * the two holds it, or the plainest group that does; it stands in braces again where a break can
 * have made both groups, neither half standing in braces alone. */
litryn_result litryn_general_codes_joined(const general_context *c, const scope codes[2], size_t a,
                                          size_t b, const unsigned char *typed, size_t length,
                                          respelling spelled[2], const respelling *out[2]);

/* A scope's header written again before what it keeps from `at`: a block's with the line ending
 * that sets its text on a line of its own, a `\\verbatim`'s with its opener's and the indentation
 * of `at`'s line, so its lines keep the indentation they share. */
litryn_result litryn_general_reopen_scope(const general_context *c, const scope *s, size_t at,
                                          litryn_vector *out);

/* A heading parted in two, begun again for the second: its first keeps the id. `line` as
 * litryn_general_open_scope takes it. */
litryn_result litryn_general_reopen_heading(const general_context *c, const scope *s, bool line,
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

/* The line endings among the blanks from *at up to `edge`, `after` it or before it, which *at is
 * moved past. */
size_t litryn_general_lines_past(const general_context *c, size_t edge, bool after, size_t *at);

/* Whether a scope is a `\\list`. */
bool litryn_general_is_list(const general_context *c, const scope *s);

/* Whether the headers of two scopes are the same bytes. */
bool litryn_general_header_same(const general_context *c, const scope *a, const scope *b);

/* The list right beside the place `at` of the body `body`, `after` it or before, with nothing but
 * blanks between: *out. */
bool litryn_general_list_beside(const general_context *c, size_t body, size_t at, bool after,
                                scope *out);

/* Whether `id` is an empty paragraph's marker, `\\blankline`. */
bool litryn_general_is_marker(const general_context *c, size_t id,
                              const litryn_syntax_node_info *info);

/* Whether [from, to) of the part `id` of a paragraph shows nothing at the paragraph's edge: blanks,
 * a comment, a call that takes no room there or an inline command holding no more. In a heading, a
 * caption or an item, `unit`, no `\\space` or line break does either: text of these alone makes
 * none. */
bool litryn_general_part_bare(const general_context *c, size_t id,
                              const litryn_syntax_node_info *info, size_t from, size_t to,
                              bool unit);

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

/* Whether the scope `s` shows nothing on one side of the place `at` in its body, after it or
 * before. */
bool litryn_general_scope_edge(const general_context *c, const scope *s, size_t at, bool after);

/* What the body of `s` holds beside the place `at` in it, after it or before it, but for blanks and
 * comments: its extent, false for nothing. *part is its scope where it is one: an item of a list,
 * one of the lists a text holds. */
bool litryn_general_list_part(const general_context *c, const scope *s, size_t at, bool after,
                              span *out, scope *part);

/* Whether the body `id` of an item shows nothing but one empty paragraph's marker at most, counted
 * in *markers. */
bool litryn_general_item_bare(const general_context *c, size_t id, size_t *markers);

/* Whether the body of `s` holds items, not paragraphs. */
bool litryn_general_holds_items(const general_context *c, const scope *s);

/* The scopes of `path` down to and with its innermost item, 0 for none or where nothing stands
 * round its list: the item is its at[level - 1], its list at[level - 2]. */
size_t litryn_general_item_level(const scope_path *path);

/* What a body holds round a place of it. */
typedef enum general_round_kind
{
    GENERAL_ROUND_NOTHING, /* An empty line, or an edge between two blocks. */
    GENERAL_ROUND_MARKER,  /* The `\\blankline` of an empty paragraph. */
    GENERAL_ROUND_BLOCK,   /* A block on lines of its own. */
    GENERAL_ROUND_TEXT     /* A paragraph's text. */
} general_round_kind;

typedef struct general_round
{
    general_round_kind held;
    /* Of it, with the comments on the lines right above it and below, and, for text, past the
     * blocks among its lines; the place itself where nothing stands there. */
    size_t start, end;
    bool first, last; /* Nothing of it shows before the place, or after it. */
} general_round;

/* That round [from, to), a place of the body `body` or a scope in it. */
general_round litryn_general_round(const general_context *c, size_t body, size_t from, size_t to);

/* Whether nothing shows before the place `at` of the body `body`, or a `\\break` right there. */
bool litryn_general_break_beside(const general_context *c, size_t body, size_t at);

/* Where what the body `body` shows after the place `at` starts, or before it ends: inside the
 * scopes that stand there, but not in a note's text or maths. False where it shows nothing on that
 * side. */
bool litryn_general_shown_text(const general_context *c, size_t body, size_t at, bool after,
                               size_t *out);

/* The spaces the text at `to` begins its line with, from `last`, past those that only set its line
 * in: the indentation of the line on which what ends at `from` in `body` scopes of `p`, the text
 * before it or, `behind`, the list that text ends, stands. Where that is its opener's line (not
 * *own) none do, as Enter leaves a space there; in an item or a cell whose text begins on its
 * opener's line all do, which Enter never parts into two paragraphs. */
size_t litryn_general_set_in(const general_context *c, const scope_path *p, size_t body,
                             bool behind, size_t from, size_t last, size_t to, bool *own);

/* Whether the bytes just before `at` end a bare command's name, which a following name
 * character, option list, body or literal group would extend or attach to. For a letter
 * that could qualify a name, pass dotted to admit and report a final dot too. */
bool litryn_general_bare_command_before(const general_context *c, size_t at, bool *dotted);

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

/* Where words or a block written at `at` go in a body holding only blank bytes,
 * free objects or comments. A vacant line there keeps its indentation. */
litryn_result litryn_general_vacant_line(const general_context *c, const scope *body, size_t at,
                                         litryn_form_spot *spot);

/* Whether [a, b) is the caret's place in an empty body or bare cell, or its paragraph's
 * marker. The first words there stand at *spot, on a line of their own where the body is
 * written over several lines or is a paginate's (EDITING "Written source"). */
litryn_result litryn_general_empty_paragraph(const general_context *c, const scope *in, size_t a,
                                             size_t b, litryn_form_spot *spot, bool *found);

/* `e`, whose bytes are the plan's last and stand in place of a paragraph of `in` that holds
 * nothing, made a paragraph of its own (EDITING "Empty paragraphs and blocks"): the line endings it
 * needs at the edges of its marker [spot.at, past) are written round it. In a body that shows
 * nothing (e->start == e->end), `spot` is where it goes. *caret, a place in its bytes, becomes the
 * one in the source they make. */
litryn_result litryn_general_stand_alone(const general_context *c, litryn_general_edit *g,
                                         const scope *in, litryn_form_spot spot, size_t past,
                                         planned_edit *e, size_t *caret);

/* Whether node `id` holds prose text of its own: a text run, not blank, at any depth outside
 * arguments, also in a body a missing brace leaves open. */
litryn_result litryn_general_holds_prose(const general_context *c, size_t id, bool *out);

/* Whether the call `id` is part of the text it stands in: a text atom (`\\blankline`, `\\break`,
 * `\\space`…), an inline scope, a `\\verb`, a field or a note's mark. Any other is a thing of its
 * own. */
bool litryn_general_inline_call(const general_context *c, size_t id);

/* The first comment under `id` that stands whole in [from, to). */
bool litryn_general_comment_in(const general_context *c, size_t id, size_t from, size_t to,
                               size_t comment[2]);

/* The comment that stands behind `at` on its line. */
bool litryn_general_comment_behind(const general_context *c, size_t at, size_t comment[2]);

/* The plan's bytes from `start` on hold comments of the source written again. */
void litryn_general_notes_held(litryn_general_edit *g, size_t start);

/* Whether the plan's last bytes are a comment's, on whose line nothing more goes. */
bool litryn_general_ends_noted(const litryn_general_edit *g);

/* Where comments written again stand: each below what is written, on a line of its own, the one
 * behind a place on its line staying there (NOTES_BEHIND); or above what comes next, from the start
 * of a line on, which what comes next has then. */
typedef enum notes_place
{
    NOTES_BELOW,
    NOTES_BEHIND,
    NOTES_ABOVE
} notes_place;

/* `count` line endings of the document's and, with any, the spaces `indent` that the text after
 * them starts with. */
litryn_result litryn_general_lines(const general_context *c, litryn_general_edit *g, size_t count,
                                   span indent);

/* What `body`, which shows nothing, leaves in its place, each on a line of its own that starts with
 * `indent`: its comments and what takes no room in it, and `empty` an empty paragraph, where its
 * own stands or after them. *marker is where that is in the plan's bytes, *kept whether anything
 * else is, *noted whether a comment ends it. */
litryn_result litryn_general_parts_left(const general_context *c, litryn_general_edit *g,
                                        const scope *body, bool empty, span indent, size_t *marker,
                                        bool *kept, bool *noted);

/* Writes the comments of the source [from, to) again in the body of `in`, on lines of their own:
 * one that stands on one there as far in as it does, which the others, *indent, follow. In text
 * each has the blank that makes it a comment. */
litryn_result litryn_general_write_notes(const general_context *c, litryn_general_edit *g,
                                         const scope *in, size_t from, size_t to, span *indent,
                                         notes_place place);

/* The literal text of a scope's literal body: between its opener and its closer, the line
 * endings that belong to them left out (FRONTEND "Literal groups"). */
void litryn_general_payload(const general_context *c, const scope *s, size_t *from, size_t *to);

/* Where the text of `s` starts on the line after its opener, or the opener's end where text stands
 * on its line. */
size_t litryn_general_opener_line(const general_context *c, const scope *s);

/* Whether an object standing free lies in [from, to). */
bool litryn_general_free_within(const general_context *c, size_t from, size_t to);

/* The objects standing free in [from, to), which a join of the texts round them keeps, one after
 * another without the spacing between them. */
litryn_result litryn_general_kept_free(const general_context *c, size_t from, size_t to,
                                       litryn_vector *out);

/* Where the spaces and line endings before `at` start. */
size_t litryn_general_blank_start(const general_context *c, size_t at);

/* Where the spaces and line endings from `at` end. */
size_t litryn_general_blank_end(const general_context *c, size_t at);

/* Past the spaces, line endings and comments that start at `at`, up to `limit`. */
size_t litryn_general_noted_end(const general_context *c, size_t at, size_t limit);

/* Before the spaces, line endings and comments that end at `at`, down to `limit`. */
size_t litryn_general_noted_start(const general_context *c, size_t at, size_t limit);

/* Whether `at` starts a paragraph of the body opening at `open`: the body's edge or a blank line
 * before it, past spaces and comments' lines. *left is where the spaces on its line start. */
bool litryn_general_paragraph_left(const general_context *c, size_t open, size_t at, size_t *left);

/* Whether `at` ends a paragraph of the body closing at `close`, as paragraph_left. */
bool litryn_general_paragraph_right(const general_context *c, size_t close, size_t at,
                                    size_t *right);

/* A caret at `at` with no more text of its paragraph after it: where the text before it ends, in
 * the inline commands that end there, if nothing but comments stands between, whose lines show
 * nothing. */
size_t litryn_general_text_end(const general_context *c, size_t at);

/* Where the text goes on from `at`: past the comments that stand there. */
size_t litryn_general_text_start(const general_context *c, size_t at);

/* Whether more text of its paragraph follows `at`, which stands in the scopes `path`, also past the
 * inline commands that end there. */
bool litryn_general_text_follows(const general_context *c, const scope_path *path, size_t at);

/* Where comments go on lines of their own below the text at `at`, which stands in the scopes
 * `path`: before the next line ending there of its paragraph's text, in the `level`th scope of
 * `path` or in one within that, or at the paragraph's end. */
size_t litryn_general_line_below(const general_context *c, const scope_path *path, size_t level,
                                 size_t at);

/* Where the line ending before `line` starts; `line` where none stands there. */
size_t litryn_general_ending_start(const general_context *c, size_t line);

/* A deletion [*a, *b) of all that its line holds takes the line too: with the line ending after it
 * where text or a comment goes on there, or with the one before it at the end of its body, which
 * closes at `close`, and where only a comment stands before it. Where the edit writes something of
 * a command there (`written`), no comment's line goes. */
void litryn_general_blank_line(const general_context *c, size_t close, bool written, size_t *a,
                               size_t *b);

/* Whether the edit of a range from `at` leaves one of the inline commands round it, those below
 * `common`, with text of its own, whose brace it writes there. */
bool litryn_general_brace_written(const scope_path *path, size_t common, size_t at, bool after);

/* Where the line of `s`'s closer starts, its line ending with it, or the closer where text stands
 * on its line: a body written on lines of its own closes on one. */
size_t litryn_general_closer_line(const general_context *c, const scope *s);

/* Where the closer of `s` is copied from behind what it keeps up to `kept`, `next` where it stands
 * right behind that: with its line, but behind text that is all on its opener's, or that ends with
 * a line ending and is no listing's, without. */
size_t litryn_general_closer_from(const general_context *c, const scope *s, size_t kept, bool next);

/* The scope `s` closed, as litryn_general_close_scope says, or behind a comment on a line of its
 * own, as far in as its opener's, `outer`, where it has none. */
litryn_result litryn_general_close_noted(const general_context *c, litryn_general_edit *g,
                                         const scope *s, span outer, size_t kept, bool next);

/* Whether a block takes comments below its text: one that closes on a line of its own. */
bool litryn_general_takes_notes(const general_context *c, const scope *s);

/* The blocks of `path` from `depth` down to `level` closed after what they keep up to `kept`, the
 * innermost, `next`, right behind that. The comments of what goes, [*from, to), stay in the block
 * they stand in, one behind another on its line; the innermost's stand below it where it is left
 * `empty` or takes none. *from is past those written. */
litryn_result litryn_general_close_blocks(const general_context *c, litryn_general_edit *g,
                                          const scope_path *path, size_t depth, size_t level,
                                          size_t kept, bool next, bool empty, size_t *from,
                                          size_t to, const respelling *spelled);

/* The scope `s` opened again with the comments it holds before `to`, what it keeps on a line of its
 * own behind them, which starts with the spaces `indent`: *held, or nothing where it holds none. */
litryn_result litryn_general_open_noted(const general_context *c, litryn_general_edit *g,
                                        const scope *s, size_t to, span indent, bool *held);

/* Keeps the name end of each atom in g->bytes [from, to), the plan's own bytes: typed text as
 * typing writes it, or literal text written as text. */
litryn_result litryn_general_written(litryn_general_edit *g, size_t from, size_t to);

/* Appends the atom `name` (`\\newline`, `\\blankline`), ended where end_atoms decides. */
litryn_result litryn_general_atom(litryn_general_edit *g, const char *name);

/* Source with line feeds for line endings, written with the document's. */
litryn_result litryn_general_append_lines(litryn_vector *out, const unsigned char *text,
                                          size_t length, const char *ending);

/* A paste's source put where typed text goes: as it is written, the spaces at its edges as typing
 * writes them beside others, a `|` escaped in a bare row, and a bare name at its end ended where
 * end_atoms decides. */
litryn_result litryn_general_append_pasted(litryn_general_edit *g, const unsigned char *text,
                                           size_t length, bool left, bool right, bool pipe);

/* Typed text appended to the plan's bytes as typing writes it, or a paste's source. */
litryn_result litryn_general_append_typed(litryn_general_edit *g, const void *text, size_t length,
                                          bool left, bool right, bool pipe);

/* Moves the kept atoms at or after `from` in g->bytes by `delta` (modulo, so a negative one too).
 */
void litryn_general_move_atoms(litryn_general_edit *g, size_t from, size_t to, size_t delta);

/* Whether literal text fits without changing a listing's delimiters. Where text replaces
 * a selection starting inside it, litryn_general_listing_paste chooses new delimiters instead.
 * Otherwise a brace-literal body takes no
 * brace, a literal group no `]` (either could end it), and neither a carriage return or a line
 * ending at the text's end, which its closer would take; a `\\verb`'s delimiters follow its text
 * (litryn_general_respelled, litryn_general_ending_taken), which takes all but the carriage return.
 */
bool litryn_general_literal_fits(const general_context *c, const scope *s,
                                 const unsigned char *text, size_t length);

/* Whether `text`, typed at the end of what a `\\verb` `s` keeps, ends with a line ending that the
 * closer would take, as it does where one follows the opener (FRONTEND "Literal groups"): it is
 * written twice. `closed`: the closer is written again, without the line ending it had. */
bool litryn_general_ending_taken(const general_context *c, const scope *s,
                                 const unsigned char *text, size_t length, bool closed);

/* Append the displayed text [from, to) of the listing, leaving out the shared
 * indentation and writing a line feed for each line ending. */
litryn_result litryn_general_listing_text(const general_context *c, const scope *owner, size_t from,
                                          size_t to, litryn_vector *out);

/* The text [from, to) of the `\\verbatim` `owner` written as text shows it, its lines' shared
 * indentation left out: escaped as typing writes it, a line ending `\\newline`, a tab `\\tab`
 * (each ended by `()` where what follows needs it), two hyphens starting a line `\\--`. `left`: a
 * space stands before it; `line_start`: it starts a source line. */
litryn_result litryn_general_listing_to_text(const general_context *c, const scope *owner,
                                             size_t from, size_t to, bool left, bool line_start,
                                             litryn_vector *out);

/* The text [from, to) under `id` as literal text, when it is text alone: words (a run of spaces
 * or a line break among them is one space), escapes, `\\space`, `\\newline`, `\\tab` and
 * `\\verb`. *fits is cleared by anything else (formatting, a field, a comment, a blank line). */
litryn_result litryn_general_text_to_literal(const general_context *c, size_t id, size_t from,
                                             size_t to, litryn_vector *out, bool *fits);

/* The plan's edits, in order, and the caret after them. */
litryn_result litryn_general_commit(const general_context *c, const planned_edit *edits,
                                    size_t count, size_t caret,
                                    litryn_authored_edit_affinity affinity,
                                    litryn_authored_edit_post_kind post_kind,
                                    litryn_general_edit *g, bool *planned);

/* `typed` in the place of [*a, *b) in the text of the code `s` (EDITING "Text in code"): as it
 * stands, a listing's lines keeping the indentation they share, in the delimiters that then hold
 * the text. With `whole`, nothing is planned where that leaves nothing that shows, *whole true and
 * the range all of the text: the command goes with it. */
litryn_result litryn_general_plan_code(const general_context *c, const scope *s, size_t *a,
                                       size_t *b, const unsigned char *typed, size_t length,
                                       litryn_general_edit *g, bool *planned, bool *whole);

/* Spaces a deletion's caret would follow at the end of its line, of its text or of its cell in a
 * bare row show nothing: it stands before them. */
litryn_result litryn_general_shown_caret(const general_context *c, size_t start,
                                         litryn_general_edit *g);

/* An empty plan of a document with these line endings; *out, when not NULL, is the caller's to
 * destroy whatever the result. */
litryn_result litryn_general_create(litryn_allocator allocator, const litryn_source *source,
                                    litryn_u64 revision, litryn_authored_edit_line_ending ending,
                                    litryn_general_edit **out);

/* The scope of `pa` whose paragraph a deletion of [a, b), its ends in the scopes `pa` and `pb`,
 * leaves nothing of that shows: it is empty then, whatever stands there that takes no room. NULL
 * where more of it stays, and where a paragraph's break, a blank line or the line ending before a
 * block, is the first or the last thing deleted, with which the paragraph goes too. */
const scope *litryn_general_emptied(const general_context *c, const scope_path *pa,
                                    const scope_path *pb, size_t a, size_t b);

/* A break as it is planned: the scopes round the two ends of what goes, the first `common` of which
 * hold both, how their literal text is spelled, and, once planned, the edits and their caret. */
typedef struct paragraph_break
{
    const general_context *c;
    litryn_general_edit *g;
    const scope_path *paths[2];
    size_t common;
    const respelling *spelled[2];
    size_t level;     /* The scopes that stay open over the break. */
    bool marker;      /* The caret is an empty paragraph's written out: what follows it is apart. */
    bool spaced;      /* The first half ends with a space, a line ending's. */
    bool lined;       /* A line ending that is a space of the text stays with the break's two. */
    bool undone;      /* A list taken back by its command: a body left empty keeps its lines. */
    span ending_past; /* The one after the objects the second half begins with, which goes. */
    planned_edit edits[4];
    size_t count, caret;
    litryn_authored_edit_affinity affinity;
    litryn_authored_edit_post_kind kind;
    bool *planned; /* Of a plan that needs more edits, and is made by itself. */
} paragraph_break;

/* Writes the line endings missing between what the plan writes in the body of `s`, an empty
 * paragraph's marker or `words`, and what stands behind it, from *at on: a blank line parts text
 * from it, and `words` from the blocks a paragraph goes on past, one line ending anything else.
 * What goes on on its line stands on one of its own then, at `indent`, *at past the spaces there.
 * The closer of a body written on lines keeps its own. */
litryn_result litryn_general_line_after(const paragraph_break *k, const scope *s, bool words,
                                        span indent, size_t *at);

/* Enter over [a, b), or at the caret `a`: what the selection holds goes, and each half keeps its
 * scopes. */
litryn_result litryn_general_plan_break(paragraph_break *k, size_t a, size_t b, size_t a_blocks,
                                        size_t b_blocks);

/* A deletion or typing whose two ends' paragraphs cannot join (literal text taking what it cannot
 * hold, a table) leaves them apart, as Enter does, the typed text at the first's end. */
litryn_result litryn_general_plan_apart(paragraph_break *k, size_t a, size_t b,
                                        const unsigned char *text, size_t length);

#endif
