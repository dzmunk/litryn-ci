/* The general edit (EDITING "The general edit") plans Enter, Backspace, Delete and every
 * edit over a selection. It rewrites the affected paragraphs' source and checks the result
 * by lexing, parsing and lowering those paragraphs alone in their enclosing scopes. */
#ifndef LITRYN_EDIT_GENERAL_H
#define LITRYN_EDIT_GENERAL_H

#include "authored_edit.h"
#include "edit_fragment.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "prose_group.h"
#include "source_form.h"

typedef struct litryn_general_edit litryn_general_edit;

/* What the page shows round an edit, which its bytes alone do not tell. */
typedef struct litryn_general_edit_shown
{
    /* The objects standing free there, margin notes with them (litryn_authored_origin, in order;
     * NULL for none), which take no room: a replacement that joins the texts round them keeps them
     * between the two, and a split at the text after them finds nothing before it. */
    const litryn_vector *free;
    /* Whether a space written first in the typed text, or last, would show nothing for what stands
     * beside it: a paragraph's edge, another space, a `\newline` or a `\tab`. */
    bool hides[2];
    /* The white space of a join that stays between the commands ending the first text and those
     * beginning the second (litryn_general_seam), empty for none, and whether the caret goes after
     * it. */
    size_t kept[2];
    bool past_kept;
    /* Whether a range that is an empty paragraph's marker is selected; it is the caret in that
     * paragraph otherwise. */
    bool selected;
    /* Whether the range starts in the paragraph before its text's, at the end of an object on a
     * line of its own, and so takes the break between the two. */
    bool from_before;
    /* Where the call starts of a command that takes inline content in whose text a deletion stands,
     * the outermost of several; 0 for none. What stands round it goes on in the same paragraph.
     * And whether blank bytes that are all it leaves there show a space, which that text keeps. */
    size_t call;
    bool call_blank;
    /* The caret stands in text or beside an object, so this is not the first
     * insertion into an otherwise empty body. */
    bool occupied;
} litryn_general_edit_shown;

typedef enum litryn_general_edit_kind
{
    /* The selection replaced by the typed text (none for Delete, Backspace or Cut): the earlier
     * end's paragraph keeps its kind and takes the later end's kept text. */
    LITRYN_GENERAL_EDIT_REPLACE = 0,
    /* Enter over the selection: what it holds goes, each end keeping its own structure. */
    LITRYN_GENERAL_EDIT_SPLIT
} litryn_general_edit_kind;

/* Plans the edit of the source bytes [start, end) of `source` at `revision`, whose current syntax
 * tree is `syntax`: `text` (displayed text, UTF-8, `length` bytes; NULL and 0 for none) replacing
 * them, or the split; a caret (start == end) takes typed text or the split. A range from one
 * table cell to another of one table, or from a cell to text outside its table, clears the cells
 * instead (EDITING "Clearing cells"); literal text a join moves is written for the body it comes
 * into. *out is NULL when the source holds no form the general edit rewrites (the range's ends in
 * different texts, as in a note and round it, a range into options outside a header's or footer's
 * Content, maths or typed text holding a carriage return). In code a typed line feed is written
 * with the document's line ending, elsewhere as `\newline`. Without `shown` nothing
 * stands free there, and the bytes beside the typed text say what hides a space of it. The edits
 * are ascending and disjoint, and the plan owns their bytes; there are none when a deletion from
 * one cell to another takes no text of theirs. */
litryn_result litryn_general_edit_plan(litryn_allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, const void *text, size_t length,
                                       litryn_general_edit_kind kind,
                                       const litryn_general_edit_shown *shown,
                                       litryn_authored_edit_line_ending ending,
                                       litryn_general_edit **out);

/* Plans items leaving their lists (EDITING "An item leaves its list"): the innermost round each of
 * `places`, which are ascending. What an item holds becomes text of the body that holds its list,
 * in a `\block` of the item's own options, an empty paragraph where it holds nothing; the list
 * closes before those that leave and opens again behind them. With `starts`, as a key asks, only
 * from the start of an item's words, and a body that held the list alone is emptied; else that body
 * keeps the lines round the list. *out is NULL where a place stands in no item, or not there; its
 * caret is the first place's. */
litryn_result litryn_general_edit_leave_plan(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             const size_t *places, size_t count, bool starts,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out);

/* An empty paragraph that Backspace or Delete takes: that at `at`, by its marker, the empty body it
 * stands in or the `\break` that starts there; with `end` past `at`, the call written there, which
 * stands apart (edit_reach) and goes as one does. */
typedef struct litryn_general_empty
{
    size_t at, end;
    bool own, backward; /* The caret is in the paragraph, not in the text beside it; which key. */
    /* Where the call starts of a declared command whose output the paragraph is all of, which goes
     * with it as a heading does; SIZE_MAX for none. */
    size_t call;
    /* What a declared command is given may be left with nothing: what the command writes beside the
     * paragraph keeps a place for the caret in its braces. */
    bool bare;
} litryn_general_empty;

/* Plans `empty` going alone (EDITING "Empty paragraphs and blocks"): its marker, or the heading,
 * `\block`, quote or item that shows nothing else, with the blocks round it that show no more. The
 * comments and what takes no room in it stay in its place, the texts either side of it stay apart,
 * those round a call among a paragraph's lines going on, and two lists of one header it stood
 * between are one. *out is NULL where none stands there, and for the one line of a cell, a caption,
 * a note or a command's text. Its caret is the empty line of a body that shows nothing more,
 * LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, or the place where the paragraph stood, which need not
 * take one. Three join the text beside instead, *out is NULL and [joins[0], joins[1]) what goes
 * with it, empty for any other: one that begins an item after another, for a key between the two;
 * one of an item that holds what takes no room; and the last item of a list, for Backspace in the
 * text behind it. */
litryn_result litryn_general_edit_empty_plan(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             const litryn_general_empty *empty,
                                             litryn_authored_edit_line_ending ending,
                                             size_t joins[2], litryn_general_edit **out);

/* What a key at the edge of a text comes to past it, whatever blocks end and begin between, blanks,
 * comments and what takes no room (EDITING "Joins"). */
typedef enum litryn_general_reach_kind
{
    /* Nothing it may take: the edge of a cell, a caption, a note or a declared command's text, a
     * letter of the paragraph itself, or a call holding text of its own, as a table does. */
    LITRYN_GENERAL_REACH_NONE,
    LITRYN_GENERAL_REACH_EMPTY,    /* An empty paragraph or a `\break` (edit_empty_plan). */
    LITRYN_GENERAL_REACH_CALL,     /* A call in the paragraph's lines, which goes whole. */
    LITRYN_GENERAL_REACH_APART,    /* One that has its paragraph to itself. */
    LITRYN_GENERAL_REACH_PARAGRAPH /* The text of another paragraph, which joins this one. */
} litryn_general_reach_kind;

typedef struct litryn_general_reach
{
    litryn_general_reach_kind kind;
    /* The call's; a place in the empty paragraph, or the other text's edge at the key, twice. */
    size_t start, end;
} litryn_general_reach;

litryn_result litryn_general_edit_reach(const litryn_source *source, litryn_u64 revision,
                                        const litryn_syntax_tree *syntax, size_t at, bool after,
                                        litryn_general_reach *out);

/* Whether [from, to) is one call that holds no text of its own. */
litryn_result litryn_general_edit_one_call(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t from, size_t to,
                                           bool *out);

/* Where a paste goes: into a paragraph's text or at an empty line; the same where the place takes
 * text of one paragraph alone, as a heading, a caption and a table's cell do; or between two
 * blocks, where a paragraph of its own stands. A command's own `\\break` parts a heading in two
 * too. */
typedef enum litryn_general_paste_place
{
    LITRYN_GENERAL_PASTE_TEXT,
    LITRYN_GENERAL_PASTE_ONE_PARAGRAPH,
    LITRYN_GENERAL_PASTE_BETWEEN,
    LITRYN_GENERAL_PASTE_BREAK
} litryn_general_paste_place;

/* Literal prose as typing writes it. Also used for the displayed marker a paste keeps
 * from the plain text of a list. */
litryn_result litryn_general_encode_typed(litryn_vector *bytes, const void *text, size_t length,
                                          bool left, bool right, bool pipe);

/* Plans a paste of copied source in place of the source bytes [start, end), as
 * litryn_general_edit_plan does typed text (EDITING "Copied source"): text of one paragraph goes
 * in as typed text; paragraphs and blocks part the paragraph there, whose halves take the first's
 * and the last's text; a list's items pasted in an item are items of its list. A heading, a caption
 * or a table's cell is found here to take one paragraph's text alone. *out is NULL where the place
 * cannot take what the fragment holds. *lines then says whether a single paragraph could
 * take the text of the copy as lines. */
litryn_result litryn_general_edit_paste_plan(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             size_t start, size_t end, const litryn_fragment *,
                                             litryn_general_paste_place at,
                                             litryn_authored_edit_line_ending ending, bool *lines,
                                             litryn_general_edit **out);

/* Where a block goes that a command puts at the caret (EDITING "Blocks at the caret"). */
typedef enum litryn_general_block_place
{
    LITRYN_GENERAL_BLOCK_AFTER, /* After the paragraph there, in place of an empty one. */
    LITRYN_GENERAL_BLOCK_FIRST, /* Before all of the text there: a title. */
    LITRYN_GENERAL_BLOCK_BREAK  /* Between the text before the place and what follows: a break. */
} litryn_general_block_place;

/* Plans the block `f` for the caret or selection [start, end): on lines of its own as deep as those
 * beside it, a blank line apart from them. It stands in the innermost body round the place that
 * may hold a block, or with `outer` that many further out, *out NULL when none is left; not in the
 * `\\block` or `\\quote` of that paragraph alone, nor out of the text's `\\paginate`, story or
 * frame. An empty paragraph goes after a block that would end its text with no place for a caret
 * behind it, and before a break where nothing else shows before that, which would move nothing. The
 * plan leaves the caret in the block's first text, all of it selected, else behind the block, else
 * at what follows. *place, in [start, end) or its body, is where it stands: what may stand there is
 * asked with it. A break takes the place of a selection; the others leave it. */
litryn_result litryn_general_edit_block_plan(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             size_t start, size_t end, const litryn_fragment *f,
                                             litryn_general_block_place where, size_t outer,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out, size_t *place);

/* Plans the `\\endnotes` that sets the endnotes written in [from, to), at the end of their text, a
 * blank line apart from it: *out is NULL where none is written there, or one after them collects
 * them already (LANGUAGE "Notes"). */
litryn_result litryn_general_edit_endnotes_plan(litryn_allocator, const litryn_source *source,
                                                litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t from,
                                                size_t to, litryn_authored_edit_line_ending ending,
                                                litryn_general_edit **out);

/* Whether `at` stands on a line with nothing on it in a body that holds blocks: no paragraph is
 * there yet, and one can be. A \\quote, an \\item or such a body with nothing in it is an empty
 * paragraph itself. */
litryn_result litryn_general_edit_empty_place(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              bool *out);

/* Whether the fragment's byte `at` stands in the header of a block whose text the paste joins to a
 * paragraph there: the block, its id with it, is not in the document. */
bool litryn_general_edit_sheds(const litryn_general_edit *, size_t at);

/* Whether Source can surround [start, end) with a code command. Both
 * delimiters must stand in the same body, outside calls, escapes and comments. */
litryn_result litryn_general_edit_enclose_code(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t start,
                                               size_t end, bool *out);

/* Whether the edit changes the text of one `\\verb` or `\\verbatim` alone, whose spaces and line
 * endings are its own bytes. */
bool litryn_general_edit_in_code(const litryn_general_edit *);

/* Whether [start, end) stands in one literal text, a listing's or maths, which takes characters
 * alone: *literal. */
litryn_result litryn_general_edit_in_literal(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             size_t start, size_t end, bool *literal);

/* The code whose text [start, end) holds `at`, begins or ends there: a `\\verb`'s, in a line, or a
 * `\\verbatim`'s, a listing. */
typedef enum litryn_general_code_kind
{
    LITRYN_GENERAL_CODE_NONE = 0,
    LITRYN_GENERAL_CODE_IN_LINE,
    LITRYN_GENERAL_CODE_LISTING
} litryn_general_code_kind;

typedef struct litryn_general_code
{
    litryn_general_code_kind kind;
    size_t start, end;
} litryn_general_code;

litryn_result litryn_general_edit_code_at(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, size_t at,
                                          litryn_general_code *out);

/* Whether `text` holds line endings alone, which as all the text of a `\\verb` would show nothing:
 * typed over all of it they take the command with it. */
bool litryn_general_edit_endings(const unsigned char *text, size_t length);

/* The literal group of prose (src/prose_group.h) whose text holds `at`, begins or ends there: *out,
 * *found false where that is other text. */
litryn_result litryn_general_edit_prose_group(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_prose_group *out, bool *found);

/* What stands right beside `at` in the inline commands round it and takes no room, only blank bytes
 * and comments between: [beside[0], beside[1]) holds it, and at a side that is `out` the outermost
 * of them, for nothing else stands before that end of any; both sides are, at `at`, without one. */
litryn_result litryn_general_edit_roomless(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t at,
                                           size_t beside[2], bool out[2]);

/* What opens the literal groups of prose whose text holds one of `places`, or begins or ends
 * there: ascending edits (litryn_source_edit), appended. The places are ascending. */
litryn_result litryn_general_edit_groups_open(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const size_t *places, size_t count,
                                              litryn_vector *edits);

/* What stands round [start, end) but its story: the openings of the scopes holding it, outermost
 * first, appended to `out`, and how many `}` close them. `text` stands inside all of them;
 * paragraphs and blocks inside those that hold them, which a heading does not. None where no source
 * is pasted: literal text, and a scope that is not closed. *margin: that story is a page's header
 * or footer. */
litryn_result litryn_general_edit_headers(litryn_allocator, const litryn_source *source,
                                          litryn_u64 revision, const litryn_syntax_tree *syntax,
                                          size_t start, size_t end, bool text, litryn_vector *out,
                                          size_t *closers, bool *margin);

/* The source of [start, end) that stands alone, appended to the empty `out` (EDITING "Copied
 * source"): what the range shows, with the inline scopes round it, a heading or another
 * paragraph's kind it takes all of, and the list or table its items or cells need, cells it does
 * not take left empty; comments stay behind, as an edit keeps them. Nothing when its plain text
 * says as much or for part of a listing. */
litryn_result litryn_general_edit_copy(litryn_allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, litryn_vector *out);

/* Whether `a` and `b` stand in one paragraph: in the same blocks (headings, `\block`s, quotes,
 * items, notes, cells, …), whatever inline scopes hold either, with no blank line between: *same.
 * Backspace or Delete reaching from one paragraph's text into another's joins the two rather than
 * taking a cluster. */
litryn_result litryn_general_edit_same_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t a,
                                                 size_t b, bool *same);

/* A join of two paragraphs: `from`, where the first's text ends, and `to`, where the second's
 * starts, a format there that holds spaces alone its own. Of the white space between, [keep, kept)
 * stays, empty for none: the space Enter found beside the caret and left there. That is the spaces
 * that end the first text; else a line ending past the blank line, alone between them, with the
 * indentation after it; else the spaces the second begins with, past the indentation of the line
 * the first ends on. Behind displayed maths on lines of its own, and where a comment stands between
 * them, the second goes on below, and its line's indentation stays. The caret of the key that joins
 * them stays at the text it stood beside: the second's, or by Delete the first's. */
typedef struct litryn_general_seam
{
    size_t from, to;
    size_t keep, kept;
    size_t caret;
    litryn_authored_edit_affinity affinity;
    bool noted; /* Whether the second goes on below a comment. */
} litryn_general_seam;

/* That of the texts either side of the white space round [from, to), or beside it, by Backspace or,
 * `forward`, by Delete. */
litryn_result litryn_general_edit_seam(const litryn_source *source, litryn_u64 revision,
                                       const litryn_syntax_tree *syntax, size_t from, size_t to,
                                       bool forward, litryn_general_seam *out);

/* The source of one space the page shows beside a deleted selection (EDITING "The space beside a
 * deletion"). */
typedef struct litryn_general_edit_space
{
    /* It can go with the selection: blank bytes, or a `\\space`, and the braces of inline commands
     * its text begins or ends in; no comment, no other command. */
    bool alone;
    bool line;  /* A line ending is among them. */
    size_t end; /* Where the innermost inline command they are in ends; SIZE_MAX for none. */
} litryn_general_edit_space;

/* That of the space in [from, to), whose ends are places in text. */
litryn_result litryn_general_edit_space_of(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t from, size_t to,
                                           litryn_general_edit_space *out);

/* The length of the line ending at `at` that ends the line of a comment, the source's or, not NULL,
 * one the edit `written`, which ends there, writes last; 0 for any other place: what is written
 * after a comment stands after that. */
litryn_result litryn_general_edit_note_ending(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const litryn_source_edit *written, size_t at,
                                              size_t *length);

/* An inline command, its body's text in [open_end, close_start). `blank`: some of that stays. */
typedef struct litryn_general_edit_round
{
    size_t start, open_end, close_start, end;
    size_t group; /* The bytes of its literal group's delimiters, [[ and ]]; 0 in braces. */
    bool format;  /* A mark, a script, `\\underline`, `\\color` or `\\format`. */
    bool link;
    bool blank;
} litryn_general_edit_round;

/* The inline commands round `at`, a place of text, of whose text the deletion of [from, to) leaves
 * nothing but blank bytes, comments and the braces of others: litryn_general_edit_round, the
 * innermost first, appended to `out`. So is each command from the one whose call starts at `call`
 * in, litryn_general_edit_shown's; 0 for none. */
litryn_result litryn_general_edit_left_blank(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t from,
                                             size_t to, size_t at, size_t call, litryn_vector *out);

/* The formats of the text at `at`, a place of text, which a paragraph begun behind it does not
 * have: litryn_general_edit_round, the innermost first, appended to `out`. None in a heading, a
 * title, an author or a caption, whose look ends with it. */
litryn_result litryn_general_edit_formats_round(const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t at,
                                                litryn_vector *out);

/* Whether these checked edits bring another byte against a surviving incomplete prose escape
 * or give a bare group to a command that has no body, or to a script marker they write. */
bool litryn_general_edit_extends_problem(const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         const litryn_source_edit *edits, size_t count);

/* A soft hyphen (`\\-`) that a hyphen comes to stand right after would read with it as the two of
 * `\\--`, and a `\\--` parted after its first hyphen would leave a soft one. `edits`, a list of
 * litryn_source_edit, ascending and disjoint, take the soft hyphen along in the one case, or insert
 * none, and the backslash in the other, a bare command's name before it ended, so that each hyphen
 * shows as it did. The `places`, `count` of them in the text they make, move with them. */
litryn_result litryn_general_edit_hyphens(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, litryn_vector *edits,
                                          size_t *places, size_t count);

/* What stands beside `edits`, a list of litryn_source_edit, ascending and disjoint, reads as it
 * did, as beside a plan's: a command name ends before what they bring to it that would go on with
 * it, two hyphens they bring to a line's start and brackets they bring to a command take a
 * backslash, and hyphens stay as litryn_general_edit_hyphens has them. What they insert is then in
 * `bytes`, and the `places`, `count` of them in the text they make, stand after a name's end and
 * before a backslash. *stays is false where a comment would begin or end all the same, or a
 * problem's text read otherwise (litryn_general_edit_extends_problem); the edits are of no use
 * then. */
litryn_result litryn_general_edit_seams(litryn_allocator, const litryn_source *source,
                                        litryn_u64 revision, const litryn_syntax_tree *syntax,
                                        litryn_vector *edits, litryn_vector *bytes, size_t *places,
                                        size_t count, bool *stays);

/* The body of the command whose call starts at `at`, [body[0], body[1]) between its braces or a
 * literal group's delimiters: *found false for a command without one. */
litryn_result litryn_general_edit_call_body(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t at,
                                            size_t body[2], bool *found);

/* The calls whole in [from, to) that take no room in their line, an object standing free, a margin
 * note and, `pages`, a page or spread written in the text, but for those in a call that goes with
 * the range: what a key takes leaves them (EDITING "Objects standing free"). A
 * litryn_authored_origin each, in source order, appended to `out`. */
litryn_result litryn_general_edit_free_within(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t from,
                                              size_t to, bool pages, litryn_vector *out);

/* Whether the call that starts at `at` is one a key beside it selects before the next takes it
 * (EDITING "The general edit"): displayed maths, an object, a figure, the contents or the endnotes.
 * [line[0], line[1]) are the lines it has to itself, their indentation too, else the call. */
litryn_result litryn_general_edit_call_apart(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             size_t line[2], bool *found);

/* What stands right beside a place in a body, no blank line between. */
typedef enum litryn_general_beside
{
    LITRYN_GENERAL_BESIDE_NONE,   /* Nothing, or what ends a paragraph itself, as a heading does. */
    LITRYN_GENERAL_BESIDE_BLOCK,  /* A block that may stand among a paragraph's lines, as a list. */
    LITRYN_GENERAL_BESIDE_WITHIN, /* One that does: the paragraph's text goes on past it. */
    LITRYN_GENERAL_BESIDE_TEXT    /* Another paragraph's text. */
} litryn_general_beside;

/* Where a command written round one whole paragraph opens and closes. */
typedef struct litryn_general_paragraph
{
    /* In the body that holds it: outside the inline commands that hold nothing else, the objects
     * taking no room before its text and the comments at its edges left out. In a literal group of
     * prose too, which what is written there opens (litryn_general_edit_groups_open). Both SIZE_MAX
     * where a command holds its text only in part, and where nothing can be written round it: in
     * code or in maths. */
    size_t start, end;
    litryn_general_beside beside[2]; /* Before a block and after it; none for text. */
    bool alone; /* Nothing else stands in a block's body but objects taking no room before it. */
} litryn_general_paragraph;

/* That of the paragraph whose text is [from, to), or of the block whose call that is: a heading or
 * a `\\block` is a paragraph by itself, whatever text stands beside it. For the caret in an
 * empty body this gives the line where its first words will go. */
litryn_result litryn_general_edit_paragraph(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, litryn_general_paragraph *out);

/* What stands right beside the place `at` in the body that holds it, `after` it or before. */
litryn_result litryn_general_edit_beside(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool after,
                                         litryn_general_beside *out);

/* Whether nothing but spaces, line endings and comments stands in the source's [from, to). */
litryn_result litryn_general_edit_comments_only(const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t from,
                                                size_t to, bool *out);

/* `edits`, a list of litryn_source_edit, ascending and disjoint, changed so that what they leave
 * right beside them reads as it did (LANGUAGE "Comments and escapes"): a comment ends with its
 * line, one that stood first on its line still does, and text that comes to stand first on its
 * line, `-- `, takes a backslash and is none. What they insert anew for that is in `bytes`. */
litryn_result litryn_general_edit_lines(const litryn_source *source, litryn_u64 revision,
                                        const litryn_syntax_tree *syntax, litryn_vector *edits,
                                        litryn_vector *bytes);

/* Whether the body holding the place `at` holds one paragraph or one block alone, comments and what
 * takes no room before a paragraph's text left out; so is an empty one's. */
litryn_result litryn_general_edit_single(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool *out);

/* Capture bounds the reads of the syntax records and source bytes of a place. */
typedef struct litryn_general_reads
{
    size_t records;
    size_t bytes;
    litryn_authored_edit_measurement *work;
    bool limited;
} litryn_general_reads;

/* Where a caret stands at the marker [start, end) of an empty paragraph, or, for start == end,
 * in its body or bare cell that shows nothing, past free objects and below the last comment.
 * A marker stands outside inline formatting. The caller proves the authored owner
 * and its publication separately. Outside capture, pass NULL for reads. */
litryn_result litryn_general_edit_empty_stop(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *line, bool *found,
                                             litryn_general_reads *reads);

/* A paragraph or a block written by `edit` in place of an empty paragraph, [start, end) its
 * marker or, start == end, the caret's place in a body that shows nothing. It stands on its own
 * (EDITING "Empty paragraphs and blocks"). Where the edit reaches past the marker into a list,
 * the join supplies its own line ending. The caret stands `caret` bytes into what is written. */
litryn_result litryn_general_edit_stand_alone(litryn_allocator, const litryn_source *source,
                                              litryn_u64 revision, const litryn_syntax_tree *syntax,
                                              size_t start, size_t end, litryn_source_edit edit,
                                              size_t caret, litryn_authored_edit_line_ending,
                                              litryn_general_edit **out);

/* Where a call that takes no room, an object standing free, goes for the line of text starting at
 * `at` (EDITING "Written source"). Before its paragraph's `first` line it stands on a line of its
 * own, before the commands that open with that line (`\strong`, a `\heading`, a `\block`…), in a
 * `\paginate`'s text, an item, a `\block` or a `\quote`; in a table's cell, a caption, a note or
 * a command of the document's own, and before a later line, it stands in the text. *literal where
 * `at` stands inside literal text, in which a call is text: it goes nowhere there. */
litryn_result litryn_general_edit_object_place(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t at,
                                               bool first, litryn_form_spot *out, bool *literal);

/* Whether `at` stands in a figure's or a table's caption, which holds one paragraph: at its start,
 * and in one written before its picture or rows, no second one has a place (EDITING "Enter in a
 * heading or a list item"). */
litryn_result litryn_general_edit_in_caption(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             bool *out);

/* Whether the object written at `at` is of the text round it, *out: in its line, as an inline
 * formula is, or taking no room there. A call on lines of its own parts two paragraphs. */
litryn_result litryn_general_edit_in_text(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, size_t at, bool *out);

/* Whether the call written at `at` is a margin note (`anchor: outside` or `inside`) of the line the
 * place `caret` beside it is on, *out: no line ending stands between them. */
litryn_result litryn_general_edit_margin_note(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              size_t caret, bool *out);

/* Borrow the complete batch and its inserted bytes until the plan is destroyed.
 * The same source must still stand at the revision the plan read. */
litryn_result litryn_general_edit_batch(const litryn_general_edit *g, const litryn_source *source,
                                        const litryn_source_edit **edits, size_t *count);
/* The caret the edit leaves, in the bytes it makes. */
litryn_authored_edit_post_selection litryn_general_edit_post(const litryn_general_edit *);

void litryn_general_edit_destroy(litryn_general_edit *);

/* The smallest literal group level holding `text`, starting at `level`. Braces
 * come before zero and hold balanced text. A closer on its own line cannot
 * complete a partial closer at the end of the payload (FRONTEND "Literal groups"). */
#define LITRYN_LITERAL_BRACES SIZE_MAX
size_t litryn_literal_level(const unsigned char *text, size_t length, size_t level,
                            bool separate_closer);

/* A literal group's opener (`bracket` `[`) or closer of a level, or the brace it is with
 * LITRYN_LITERAL_BRACES. */
litryn_result litryn_general_literal_delimiter(litryn_vector *out, char bracket, size_t level);

#endif
