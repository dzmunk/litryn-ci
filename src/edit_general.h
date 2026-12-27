/* The general edit (EDITING "The general edit"): every Enter, and typing or a deletion over a
 * selection that the specialised planners do not take, planned by rewriting the affected
 * paragraphs' source so it stays well formed, and checked by lexing, parsing and lowering those
 * paragraphs alone in their enclosing scopes. */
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
 * Content, both ends in one literal body, maths, typed text holding a carriage return or what its
 * literal body cannot hold); a typed line feed is written `\newline`. Without `shown` nothing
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

/* Where a paste goes: into a paragraph's text or at an empty line; the same where the place takes
 * text of one paragraph alone, as a heading, a caption and a table's cell do; or between two
 * blocks, where a paragraph of its own stands. */
typedef enum litryn_general_paste_place
{
    LITRYN_GENERAL_PASTE_TEXT,
    LITRYN_GENERAL_PASTE_ONE_PARAGRAPH,
    LITRYN_GENERAL_PASTE_BETWEEN
} litryn_general_paste_place;

/* Plans a paste of copied source in place of the source bytes [start, end), as
 * litryn_general_edit_plan does typed text (EDITING "Copied source"): text of one paragraph goes
 * in as typed text; paragraphs and blocks part the paragraph there, whose halves take the first's
 * and the last's text; a list's items pasted in an item are items of its list. A heading, a caption
 * or a table's cell is found here to take one paragraph's text alone. *out is NULL where the place
 * cannot take what the fragment holds. */
litryn_result litryn_general_edit_paste_plan(litryn_allocator, const litryn_source *source,
                                             litryn_u64 revision, const litryn_syntax_tree *syntax,
                                             size_t start, size_t end, const litryn_fragment *,
                                             litryn_general_paste_place place,
                                             litryn_authored_edit_line_ending ending,
                                             litryn_general_edit **out);

/* Whether the fragment's byte `at` stands in the header of a block whose text the paste joins to a
 * paragraph there: the block, its id with it, is not in the document. */
bool litryn_general_edit_sheds(const litryn_general_edit *, size_t at);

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

/* The outermost of the inline commands round `at`: [*start, *end), empty at `at` without any. */
litryn_result litryn_general_edit_inline_round(const litryn_source *source, litryn_u64 revision,
                                               const litryn_syntax_tree *syntax, size_t at,
                                               size_t *start, size_t *end);

/* What opens the literal groups of prose whose text holds one of `places`, or begins or ends
 * there: ascending edits (litryn_source_edit), appended. The places are ascending. */
litryn_result litryn_general_edit_groups_open(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax,
                                              const size_t *places, size_t count,
                                              litryn_vector *edits);

/* What stands round [start, end) but its story: the openings of the scopes holding it, outermost
 * first, appended to `out`, and how many `}` close them. `text` stands inside all of them;
 * paragraphs and blocks inside those that hold them, which a heading does not. */
litryn_result litryn_general_edit_headers(litryn_allocator, const litryn_source *source,
                                          litryn_u64 revision, const litryn_syntax_tree *syntax,
                                          size_t start, size_t end, bool text, litryn_vector *out,
                                          size_t *closers);

/* The source of [start, end) that stands alone, appended to the empty `out` (EDITING "Copied
 * source"): what the range shows, with the inline scopes round it, a heading or another
 * paragraph's kind it takes all of, and the list or table its items or cells need, cells it does
 * not take left empty; comments stay behind, as an edit keeps them. Nothing when its plain text
 * says as much, for part of a listing, or past LITRYN_FRAGMENT_BYTES. */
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
 * starts. Of the white space between, [keep, kept) stays, empty for none: the space Enter found
 * beside the caret and left there. That is the spaces that end the first text; else a line ending
 * past the blank line, alone between them, with the indentation after it; else the spaces the
 * second begins with, past the indentation of the line the first ends on. Behind displayed maths on
 * lines of its own, and where a comment stands between them, the second goes on below, and its
 * line's indentation stays. The caret of the key that joins them stays at the text it stood beside:
 * the second's, or by Delete the first's. */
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
    bool blank;
} litryn_general_edit_round;

/* The inline commands round `at`, a place of text, of whose text the deletion of [from, to) leaves
 * nothing but blank bytes, comments and the braces of others: litryn_general_edit_round, the
 * innermost first, appended to `out`. */
litryn_result litryn_general_edit_left_blank(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t from,
                                             size_t to, size_t at, litryn_vector *out);

/* A soft hyphen (`\\-`) that a hyphen comes to stand right after would read with it as the two of
 * `\\--`, and a `\\--` parted after its first hyphen would leave a soft one. `edits`, a list of
 * litryn_source_edit, ascending and disjoint, take the soft hyphen along in the one case and the
 * backslash in the other, a bare command's name before it ended, so that each hyphen shows as it
 * did; `caret`, a place in the text they make, moves with them. */
litryn_result litryn_general_edit_hyphens(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, litryn_vector *edits,
                                          size_t *caret);

/* Whether [from, to), between a caret at `to` (`before`) or `from` and the text or object beside,
 * holds one call alone, only blank bytes besides, which is a thing of its own holding no prose
 * text: *found, its extent in [*start, *end). Backspace or Delete beside such a call (an object
 * standing apart) takes it whole (EDITING "The general edit"); one holding text (a spread, a figure
 * with its caption) is never taken whole, and a field or an atom is part of the paragraph it stands
 * in, which joins. *edge: what is beside stands past the edge of the caret's own cell or caption,
 * and [from, to) is read up to there: any one call is the key's (the line break a caption begins
 * with, which no stop of the caret's precedes). */
litryn_result litryn_general_edit_lone_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, bool before, size_t *start, size_t *end,
                                            bool *edge, bool *found);

/* The body of the command whose call starts at `at`, [body[0], body[1]) between its braces or a
 * literal group's delimiters: *found false for a command without one. */
litryn_result litryn_general_edit_call_body(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t at,
                                            size_t body[2], bool *found);

/* Whether a call standing apart lies beside `at` in a key's direction (`forward`: after it), only
 * blank bytes holding a line ending between: displayed maths or an object on lines of its own,
 * which Backspace or Delete at that caret selects before the next key takes it (EDITING "The
 * general edit"); an empty paragraph's marker after `at` has none. *found, its extent with its
 * line's ending in [*start, *end), the call's own ending at *call_end. */
litryn_result litryn_general_edit_call_apart(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             bool forward, size_t *start, size_t *end,
                                             size_t *call_end, bool *found);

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
     * code, in maths and in a header's or footer's text. */
    size_t start, end;
    litryn_general_beside beside[2]; /* Before a block and after it; none for text. */
    bool alone; /* Nothing else stands in a block's body but objects taking no room before it. */
} litryn_general_paragraph;

/* That of the paragraph whose text is [from, to), or of the block whose call that is: a heading or
 * a `\\block` is a paragraph by itself, whatever text stands beside it. */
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

/* The empty line below the comments that are all a body holds once [start, end), the rest of it,
 * goes: *at, where it stands in the source as it is, SIZE_MAX where the body holds more or no
 * comment. */
litryn_result litryn_general_edit_noted_line(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *at);

/* The block whose empty body holds `at`, or the marker of an empty paragraph that is all it holds
 * (LANGUAGE "Empty blocks"). */
typedef struct litryn_general_empty_block
{
    /* A heading, `\block` or `\quote`, a paragraph of its text: Backspace or Delete takes it away
     * as [start, end), with the empty blocks it alone stands in and the spacing the text either
     * side does not need; `separate` when a blank line takes its place. */
    bool paragraph, separate;
    size_t start, end;
    /* The lines of the comments its body holds, or an item's, which stay in its place: [from, to),
     * empty without any. `line` when a line ending goes before them, `separate` after them. */
    size_t from, to;
    bool line;
} litryn_general_empty_block;

litryn_result litryn_general_edit_empty_block(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              litryn_general_empty_block *out);

/* The place a first text goes to in the empty body holding `at` (EDITING "Written source"): its
 * first line holding nothing, on a line of its own, where the body is written over several lines or
 * is a `\paginate`'s; `at` itself elsewhere, with *own false. With `shapes` the calls before `at`
 * take no room, so that a body holding only them is empty after the last. */
litryn_result litryn_general_edit_vacant(const litryn_source *source, litryn_u64 revision,
                                         const litryn_syntax_tree *syntax, size_t at, bool shapes,
                                         size_t *place, bool *own);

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

/* Where the empty paragraph is written that a deletion of [start, end), all the text a paragraph
 * shows, leaves among what else its body holds (a heading, an object or a comment beside it, other
 * paragraphs): there, or before the formats that stay round it. SIZE_MAX in a body that holds
 * nothing else, which is an empty line itself, and beside an object in a heading or a caption,
 * which holds one paragraph. */
litryn_result litryn_general_edit_empty_line(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, size_t *at);

/* Whether the object written at `at` is of the text round it, *out: in its line, as an inline
 * formula is, or taking no room there. A call on lines of its own parts two paragraphs. */
litryn_result litryn_general_edit_in_text(const litryn_source *source, litryn_u64 revision,
                                          const litryn_syntax_tree *syntax, size_t at, bool *out);

/* Whether the call written at `at` is a margin note (`anchor: outside` or `inside`) of the line the
 * place `caret` beside it is on, *out: no line ending stands between them. */
litryn_result litryn_general_edit_margin_note(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              size_t caret, bool *out);

/* Whether Backspace or Delete at a caret may not take [from, to), a join's or a step's range: the
 * key does nothing (EDITING "The general edit"). It may not where the range
 * - holds a call whole that is a thing of its own (a figure, a table, a spread or a page written
 *   in the text, an anchored object, a block), not part of the text around it (a text atom, an
 *   inline scope, a `\\verb`, a field or a note's mark); a call filling the range alone, spacing
 *   aside, is the object, field or mark beside the caret and goes whole, unless it is a thing of
 *   its own that holds text;
 * - passes through a figure's, a table's or a spread's edge;
 * - holds text across a blank line, or more than one character within a paragraph.
 * The objects standing free there (`free`, as litryn_general_edit_plan's) are no hindrance: the
 * key passes by them. */
litryn_result litryn_general_edit_held_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, const litryn_vector *free, bool *found);

/* The empty paragraph's marker beside the place `at` of a text, before it or, `after`, after it,
 * nothing between but blanks, calls that take no room there and the braces of inline commands:
 * [*start, *end) with the blanks after it, or, where its body ends there, those before it. Empty
 * for none. */
litryn_result litryn_general_edit_marker_beside(const litryn_source *source, litryn_u64 revision,
                                                const litryn_syntax_tree *syntax, size_t at,
                                                bool after, size_t *start, size_t *end);

/* Whether the empty paragraph with its marker at `at` begins an item that holds more, after another
 * item of its list: what follows it there then goes on in that one once the paragraph is taken. */
litryn_result litryn_general_edit_vacant_item(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              bool *out);

size_t litryn_general_edit_count(const litryn_general_edit *);
const litryn_source_edit *litryn_general_edit_edits(const litryn_general_edit *);
/* The caret the edit leaves, in the bytes it makes. */
litryn_authored_edit_post_selection litryn_general_edit_post(const litryn_general_edit *);

void litryn_general_edit_destroy(litryn_general_edit *);

/* Whether literal text in a literal group of this level (FRONTEND "Literal groups") would hold
 * its closer, `]=*]`, or form it with the closer's own first bytes. */
bool litryn_literal_closes(const unsigned char *payload, size_t length, size_t level);

#endif
