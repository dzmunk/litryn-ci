#ifndef LITRYN_EDIT_FORMAT_H
#define LITRYN_EDIT_FORMAT_H

#include "authored_edit.h"
#include "litryn/vector.h"

/* What selected text shows, changed one property at a time and written as a person would write it
 * (EDITING "Formatting"). The commands round the selected words and among them are read as they
 * stand (litryn_format_text_read); a change, its property given as data, is made of them, one
 * after another (litryn_format_text_change); and what then differs from the source is written
 * (litryn_format_text_edits). Whether text shows what a change asks is the evaluated text's to
 * tell: its reader sets that in the pieces and commands before each change. */

#define LITRYN_FORMAT_NONE SIZE_MAX

/* A command by what it is to the text it holds. */
typedef enum litryn_format_kind
{
    LITRYN_FORMAT_BODY = 0, /* \\heading, \\item, \\cell, \\quote, \\caption, \\title, \\author. */
    LITRYN_FORMAT_PART,     /* It holds those: \\list, \\table, \\row, \\figure. */
    LITRYN_FORMAT_CALL,     /* A document's own command with one Content. */
    LITRYN_FORMAT_LISTING,  /* \\verbatim. */
    LITRYN_FORMAT_BLOCK,
    LITRYN_FORMAT_LINK,
    LITRYN_FORMAT_NOBREAK,
    LITRYN_FORMAT_CODE, /* \\verb. */
    LITRYN_FORMAT_FORMAT,
    LITRYN_FORMAT_COLOR,
    LITRYN_FORMAT_UNDERLINE,
    LITRYN_FORMAT_STRONG,
    LITRYN_FORMAT_EMPHASIS,
    LITRYN_FORMAT_STRIKE,
    LITRYN_FORMAT_SUPERSCRIPT,
    LITRYN_FORMAT_SUBSCRIPT
} litryn_format_kind;

/* A command that is one property, `value` its value, and its opening; `opening` is NULL for a kind
 * that is not. */
typedef struct litryn_format_mark
{
    const char *opening, *property, *value;
} litryn_format_mark;

litryn_format_mark litryn_format_mark_of(litryn_format_kind kind);

/* Whether text shows what a change asks, where that is known. */
typedef enum litryn_format_answer
{
    LITRYN_FORMAT_UNKNOWN = 0,
    LITRYN_FORMAT_NO,
    LITRYN_FORMAT_YES
} litryn_format_answer;

/* What a command gives its text of the property a change is of, as the source stands. */
typedef struct litryn_format_fact
{
    litryn_format_answer inside; /* Whether the text directly in it shows what is asked. */
    /* Whether its style, a `for:` style, its built-in look or its definition sets the property,
     * beneath an option of its own, and whether to what is asked. */
    bool gives;
    litryn_format_answer given;
    bool relative; /* Its own option is a part of what stands round it, as `1.2em` is, */
    bool moves;    /* and so is what it gives. */
    bool keeps;    /* A mark whose `for:` style gives its text more than the mark. */
} litryn_format_fact;

/* A command as it is written: its opening [start, open_end), the last of it from `body` on the
 * delimiter of its body, and its closing [close, end). */
typedef struct litryn_format_scope
{
    litryn_authored_handle node;
    litryn_format_kind kind;
    size_t parent; /* The command round it, or LITRYN_FORMAT_NONE. */
    size_t start, body, open_end, close, end;
    size_t first, last; /* The pieces it holds, [first, last). */
    size_t stretch;     /* The run of text it stands in (litryn_format_piece). */
    bool block;         /* It stands between paragraphs, not in a line. */
    bool blocks;        /* Its body may hold a \\block. */
    bool group; /* Its prose is written as a literal group, which takes no command as it stands. */
    bool held;  /* It is never taken whole: text goes on beside it in its paragraph, or it holds
                 * Content that is not read. */
    litryn_format_fact fact;
} litryn_format_scope;

typedef enum litryn_format_piece_kind
{
    LITRYN_FORMAT_WORDS = 0,
    LITRYN_FORMAT_LISTED, /* A block that writes its own words: \\contents, \\endnotes. */
    LITRYN_FORMAT_MATHS,  /* Words to an option and to \\strike, carried by the other marks. */
    /* An object, \\newline: it shows no format itself. A line ending's space the selection has no
     * words on both sides of, unless it is all it has. */
    LITRYN_FORMAT_CARRIED,
    LITRYN_FORMAT_TROUBLE /* Source with a problem, which no edit touches. */
} litryn_format_piece_kind;

/* Text no command starts or ends in, or a command that is one character of its line. The bytes
 * between two pieces are what starts and ends there, comments, and what parts paragraphs. */
typedef struct litryn_format_piece
{
    size_t start, end;
    size_t scope;                /* The innermost command it stands in, or LITRYN_FORMAT_NONE. */
    size_t paragraph;            /* Counted in order; a list in a paragraph's text parts it. */
    size_t stretch;              /* The same on both sides of such a list. */
    litryn_authored_handle node; /* A command that is one piece; null for text. */
    litryn_format_piece_kind kind;
    bool chosen; /* In the selection. */
    bool apart;  /* No command goes round it: a \\page in the text. */
    bool space;  /* A line ending, or spaces beside one: one space of the text. */
    bool merges; /* The spaces beside it show nothing: \\newline, \\tab, \\space(en). */
    bool blank;  /* Text of spaces, tabs and line endings alone. */
    bool parted; /* A list or another block stands in its paragraph's text. */
    bool block;  /* A command that stands between paragraphs, not in a line. */
    bool linked; /* It stands in a link the present change is of. */
    litryn_format_answer shown; /* Whether it shows what a change asks. */
    size_t path, path_count;    /* The commands round it now, outermost first. */
} litryn_format_piece;

/* One change of the selected text's property. */
typedef struct litryn_format_change
{
    /* `font-size` and the rest, `style` for a named text style, `script` for a prose script,
     * `target` for a link, which is changed whole wherever the selection reaches it or a caret
     * stands in it. */
    const char *property;
    const unsigned char *value; /* As an option writes it; none to take the property away. */
    size_t length;
    /* The command this is of (LITRYN_FORMAT_STRONG, …, or LITRYN_FORMAT_LINK), or FORMAT, */
    litryn_format_kind mark;
    bool on;         /* and whether it is put on: that command is written, no option. */
    bool paragraphs; /* Whole paragraphs take it by one \\block round them. */
} litryn_format_change;

typedef struct litryn_format_text_request
{
    litryn_allocator allocator;
    const litryn_source *source;
    litryn_source_id source_id;
    litryn_u64 revision;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
    litryn_authored_handle content;    /* The Content holding the text. */
    litryn_authored_realized realized; /* What the publication made of its calls. */
    size_t start, end;                 /* The selection; a caret's place, which selects nothing. */
    bool compact;                      /* New options are written `name:value`. */
} litryn_format_text_request;

/* The paragraphs of a flow before or after those that are read, [start, end). */
typedef struct litryn_format_gap
{
    size_t start, end;
} litryn_format_gap;

/* Where an end of the selection stands once the text is changed: on the first or the last of its
 * words; or at a place of its own, on their side of what is written there or on that of the text
 * beside them. */
typedef enum litryn_format_stands
{
    LITRYN_FORMAT_ON_WORDS,
    LITRYN_FORMAT_AT_PLACE,
    LITRYN_FORMAT_BESIDE
} litryn_format_stands;

typedef struct litryn_format_end
{
    litryn_format_stands stands;
    size_t at; /* The place. */
} litryn_format_end;

typedef struct litryn_format_text
{
    litryn_format_text_request request;
    litryn_format_end ends[2];   /* Its caller's to say. */
    litryn_vector scopes;        /* litryn_format_scope, a command after the one round it. */
    litryn_vector pieces;        /* litryn_format_piece, in order. */
    size_t first, last;          /* The pieces of the selection, [first, last). */
    size_t body_start, body_end; /* The text's own bytes. */
    /* Where text left unread before and after the selection ends and starts, the nearest to it;
     * SIZE_MAX for none. */
    size_t unread[2];
    size_t window[2];          /* What of the text was asked for, whole paragraphs read of it. */
    litryn_vector gaps;        /* litryn_format_gap: all of the body that is not read, in order. */
    litryn_format_answer base; /* Whether text outside every command shows what is asked. */
    /* The commands as the changes made so far leave them (edit_format_internal.h). */
    litryn_vector commands, options, paths, bytes;
    size_t changes;
    /* A change left words as they are: no command round them can be parted there, or, `commented`,
     * a comment stands in the option that gives them the property. */
    bool left, commented;
} litryn_format_text;

/* The text round a selection and in it, as far as the changes need it: past the selection to the
 * next word on each side. Released by litryn_format_text_destroy, whatever this returns. */
litryn_result litryn_format_text_read(const litryn_format_text_request *request,
                                      litryn_format_text *out);
void litryn_format_text_destroy(litryn_format_text *text);

/* The literal groups of prose that `edits` of the text write into or take the delimiters of, which
 * must be opened for them (src/prose_group.h): a place in the text of each, size_t, ascending. */
litryn_result litryn_format_groups_written(const litryn_format_text *, const litryn_vector *edits,
                                           litryn_vector *places);

/* The source of a text once `edits` are made that leave the commands and what they hold as they
 * are, as writing literal groups in braces does (src/prose_group.h): what it reads as then. */
typedef struct litryn_format_moved
{
    const litryn_source_edit *edits;
    size_t count;
    litryn_u64 revision;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *authored;
} litryn_format_moved;

/* `was` read again where it then stands, its selection on the same words, with what its caller has
 * set in its pieces, its commands, its `ends` and `base`. INVALID_ARGUMENT where the commands are
 * not those. Released as what litryn_format_text_read reads. */
litryn_result litryn_format_text_again(const litryn_format_text *was,
                                       const litryn_format_moved *now, litryn_format_text *out);

/* The innermost command whose text holds the place `at`, or LITRYN_FORMAT_NONE. */
size_t litryn_format_scope_holding(const litryn_format_text *text, size_t at);

/* Whether `change` can be asked of a piece: of words, of maths and a table of contents by what they
 * show; and of an object too to stand in a link. A piece not in the selection takes none, but for
 * what a link holds that the change is of. */
bool litryn_format_piece_takes(const litryn_format_text *text, const litryn_format_piece *piece,
                               const litryn_format_change *change);

/* Whether `scope` writes `property` itself, by an option, whose value's bytes are *value, or by
 * being the command it is (\\strong writes `font-weight`), which has none. */
litryn_result litryn_format_scope_writes(litryn_format_text *text, size_t scope,
                                         const char *property, bool *out,
                                         const unsigned char **value, size_t *length);

/* The value of the named style `scope` writes, *length zero for none. */
litryn_result litryn_format_scope_style(litryn_format_text *text, size_t scope,
                                        const unsigned char **value, size_t *length);

/* One property of the selected words changed, by the facts and answers its caller has set in the
 * pieces, the commands and `base` for this change. */
litryn_result litryn_format_text_change(litryn_format_text *text,
                                        const litryn_format_change *change);

/* The first or the `last` of the selected words, for an end of the selection to stand on: its own
 * byte in text that is not parted there, a block of code the change passes by or a `\\verb` it
 * takes whole. */
size_t litryn_format_selection_end(const litryn_format_text *text, bool last);

/* The edits of the source the changes come to, in `edits` (litryn_source_edit), their bytes in
 * `bytes`, and the selection they leave, by the text's `ends`. *capability says why `edits` is
 * empty where they would read as other than written, or no word could be changed. */
litryn_result litryn_format_text_edits(litryn_format_text *text, litryn_vector *edits,
                                       litryn_vector *bytes, size_t selection[2],
                                       litryn_authored_edit_capability *capability);

#endif
