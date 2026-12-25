/* The general edit (EDITING "The general edit"): a typed edit over a selection that the
 * specialised planners do not take, planned by rewriting the affected paragraphs' source so it
 * stays well formed, and checked by lexing, parsing and lowering those paragraphs alone in their
 * enclosing scopes. */
#ifndef LITRYN_EDIT_GENERAL_H
#define LITRYN_EDIT_GENERAL_H

#include "authored_edit.h"
#include "edit_fragment.h"
#include "litryn/syntax.h"
#include "litryn/vector.h"
#include "source_form.h"

typedef struct litryn_general_edit litryn_general_edit;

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
 * into. *out is NULL when the source holds no form the general edit rewrites (the selection's ends
 * in different stories, a range into options outside a header's or footer's Content, both ends in
 * one literal body, maths, typed text holding a carriage return or what its literal body cannot
 * hold); a typed line feed is written `\newline`. `free` (litryn_authored_origin, in order; NULL
 * for none) are the objects standing free there, which take no room: a replacement that joins the
 * texts round them keeps them between the two, and a split at the text after them finds nothing
 * before it. The edits are ascending and disjoint, and the plan owns their bytes; there are none
 * when a deletion's range, kept to a note's text, holds nothing. */
litryn_result litryn_general_edit_plan(litryn_allocator, const litryn_source *source,
                                       litryn_u64 revision, const litryn_syntax_tree *syntax,
                                       size_t start, size_t end, const void *text, size_t length,
                                       litryn_general_edit_kind kind, const litryn_vector *free,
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

/* Whether [from, to) holds one call alone, only blank bytes besides, holding no prose text of its
 * own: *found, its extent in [*start, *end). Backspace or Delete beside such a call (an object
 * standing apart) takes it whole (EDITING "The general edit"); one holding text (a spread, a
 * figure with its caption) is never taken whole. */
litryn_result litryn_general_edit_lone_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, size_t *start, size_t *end, bool *found);

/* Whether a call standing apart lies beside `at` in a key's direction (`forward`: after it), only
 * blank bytes holding a line ending between: displayed maths or an object on lines of its own,
 * which Backspace or Delete at that caret selects before the next key takes it (EDITING "The
 * general edit"); an empty paragraph's marker after `at` has none. *found, its extent with its
 * line's ending in [*start, *end), the call's own ending at *call_end. */
litryn_result litryn_general_edit_call_apart(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t at,
                                             bool forward, size_t *start, size_t *end,
                                             size_t *call_end, bool *found);

/* The block whose empty body holds `at` (LANGUAGE "Empty blocks"). */
typedef struct litryn_general_empty_block
{
    /* A heading, `\block` or `\quote`, a paragraph of its text: Backspace or Delete takes it away
     * as [start, end), with the empty blocks it alone stands in and the spacing the text either
     * side does not need; `separate` when a blank line takes its place. */
    bool paragraph, separate;
    size_t start, end;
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

/* Enter over the selected text [start, end). */
typedef struct litryn_general_enter_over
{
    bool caption; /* It stands in a caption, or the caret does. */
    /* It is all the text of a heading, a caption or an item: [start, end), with the wrappers
     * holding it alone, goes, and Enter is the one at that text's end. */
    bool whole;
    size_t start, end;
} litryn_general_enter_over;

litryn_result litryn_general_edit_enter_over(const litryn_source *source, litryn_u64 revision,
                                             const litryn_syntax_tree *syntax, size_t start,
                                             size_t end, litryn_general_enter_over *out);

/* Whether the body holding [start, end), a whole paragraph's text, holds more than it: a heading,
 * an object or a comment beside it, or other paragraphs. Its place is then no empty body's. False
 * in an inline scope, which holds no paragraphs. */
litryn_result litryn_general_edit_among(const litryn_source *source, litryn_u64 revision,
                                        const litryn_syntax_tree *syntax, size_t start, size_t end,
                                        bool *out);

/* Whether Backspace or Delete at a caret may not take [from, to), a join's or a step's range: the
 * key does nothing (EDITING "The general edit"). It may not where the range
 * - holds a call whole that is a thing of its own (a figure, a table, a spread or a page written
 *   in the text, an anchored object, a block), not part of the text around it (a text atom, an
 *   inline scope, a `\\verb`, a field or a note's mark); a call filling the range alone, spacing
 *   aside, is the object or field beside the caret and goes whole, unless it holds text;
 * - passes through a figure's, a table's or a spread's edge;
 * - holds text across a blank line, or more than one character within a paragraph.
 * The objects standing free there (`free`, as litryn_general_edit_plan's) are no hindrance: the
 * key passes by them. */
litryn_result litryn_general_edit_held_call(const litryn_source *source, litryn_u64 revision,
                                            const litryn_syntax_tree *syntax, size_t from,
                                            size_t to, const litryn_vector *free, bool *found);

/* Whether nothing of the paragraph `at` is in is left after it, the braces of scopes and spacing
 * aside. */
litryn_result litryn_general_edit_ends_paragraph(const litryn_source *source, litryn_u64 revision,
                                                 const litryn_syntax_tree *syntax, size_t at,
                                                 bool *out);

/* Whether the text at `at` starts a list's item: only blank bytes and objects standing free
 * (`free`, as litryn_general_edit_plan's) before it there, past the inline scopes opening with it.
 */
litryn_result litryn_general_edit_starts_item(const litryn_source *source, litryn_u64 revision,
                                              const litryn_syntax_tree *syntax, size_t at,
                                              const litryn_vector *free, bool *out);

size_t litryn_general_edit_count(const litryn_general_edit *);
const litryn_source_edit *litryn_general_edit_edits(const litryn_general_edit *);
/* The caret the edit leaves, in the bytes it makes. */
litryn_authored_edit_post_selection litryn_general_edit_post(const litryn_general_edit *);

/* The paragraph-scoped check: the paragraphs the edit rewrites, before and after it, each lexed,
 * parsed and lowered alone inside the headers of the scopes holding them. *clean when the
 * rewritten ones hold no syntax diagnostic or lowering issue more than they held and no retained
 * `--` moves to or from a line's start. The whole document is never parsed again. */
litryn_result litryn_general_edit_verify(const litryn_general_edit *, bool *clean);

void litryn_general_edit_destroy(litryn_general_edit *);

/* Whether literal text in a literal group of this level (FRONTEND "Literal groups") would hold
 * its closer, `]=*]`, or form it with the closer's own first bytes. */
bool litryn_literal_closes(const unsigned char *payload, size_t length, size_t level);

#endif
