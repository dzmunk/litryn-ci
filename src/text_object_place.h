#ifndef LITRYN_TEXT_OBJECT_PLACE_H
#define LITRYN_TEXT_OBJECT_PLACE_H

#include "page_geometry.h"
#include "text_paragraph.h"

/* Where an object written in text stands when it stands apart from its lines (LANGUAGE "Objects in
 * text"): with a text wrap over the line after it or at its column's top or foot, free beside its
 * line, or in its page's margin. The one reader of those rules, for the objects the text is set
 * around as it is composed and for those no line goes around. */

typedef enum litryn_text_object_anchor
{
    LITRYN_TEXT_OBJECT_ABOVE,
    LITRYN_TEXT_OBJECT_TOP,
    LITRYN_TEXT_OBJECT_BOTTOM,
    LITRYN_TEXT_OBJECT_FREE,
    LITRYN_TEXT_OBJECT_OUTSIDE,
    LITRYN_TEXT_OBJECT_INSIDE
} litryn_text_object_anchor;

/* Such an object as it is written; what it points at is its text's. */
typedef struct litryn_text_object_stand
{
    litryn_text_object_anchor anchor;
    /* Across its column (LITRYN_TYPOGRAPHY_ALIGN_*), for the first three, whose start is at the
     * right in a paragraph set right to left, which its reader states. */
    unsigned align;
    bool right_to_left;
    /* As wide as a `share` of its text's `measure`, which its reader states, where it has one
     * (litryn_layout_share). */
    litryn_quantity_length size[2]; /* Its width and height. */
    litryn_quantity_rational share;
    litryn_layout_unit measure;
    const litryn_quantity_length *nudge; /* Its `x` and `y`; NULL for none. */
    const litryn_publishing_wrap *wrap;
} litryn_text_object_stand;

/* Whether a paragraph's object stands apart, and how; `last` where no paragraph of its text comes
 * after it: one with a wrap has then no line to hang on and stands in its own. */
bool litryn_text_object_own(const litryn_text_paragraph_record *, bool last,
                            litryn_text_object_stand *out);
/* Whether an object written in a line does. */
bool litryn_text_object_in_line(const litryn_text_object *, litryn_text_object_stand *out);

/* A line an object's place is read from, in the coordinates of its frame: its column of that frame
 * and its top, and the box it is set in, its column's or its cell's or lane's (left, top, right,
 * bottom), never the stretch a wrap leaves it. */
typedef struct litryn_text_object_line
{
    size_t frame, column;
    litryn_layout_unit top, box[4];
} litryn_text_object_line;

typedef struct litryn_text_object_lines
{
    litryn_text_object_line own;
    /* The first of the paragraph after it: its own for one written in a line or last in its text.
     */
    litryn_text_object_line next;
    /* Where the last line of any extent before its own ends in its column; INT64_MIN for none. */
    litryn_layout_unit text_end;
} litryn_text_object_lines;

/* What the objects of one text stand in one after another: a column's top or foot, a page's left
 * or right margin, or a column where they stand `above` its lines, each below those that reach
 * over some of its width. */
typedef enum litryn_text_object_pile
{
    LITRYN_TEXT_OBJECT_PILE_NONE,
    LITRYN_TEXT_OBJECT_PILE_TOP,
    LITRYN_TEXT_OBJECT_PILE_BOTTOM,
    LITRYN_TEXT_OBJECT_PILE_LEFT,
    LITRYN_TEXT_OBJECT_PILE_RIGHT,
    LITRYN_TEXT_OBJECT_PILE_ABOVE
} litryn_text_object_pile;

typedef struct litryn_text_object_place
{
    size_t page, frame, column; /* The column `box` is counted from: its line's. */
    litryn_layout_unit box[4];  /* As a line's; its nudge moves it. */
    litryn_text_object_pile pile;
    litryn_layout_unit reach; /* How far its pile comes with it, its gap past it included. */
    /* A margin note with no room there: `box` is where it would stand, within its paper. */
    bool left_out;
    bool fits; /* Over the line after it: it ends within its column. */
} litryn_text_object_place;

/* How far the pile `at` names (its page, and its frame and column at a column's edge, whose box
 * `own` gives) comes with the objects before this one; INT64_MIN for none. */
typedef litryn_layout_unit (*litryn_text_object_reach_fn)(void *user,
                                                          const litryn_text_object_place *at,
                                                          const litryn_text_object_line *own);

litryn_result litryn_text_object_place_at(const litryn_publishing *,
                                          const litryn_text_object_stand *,
                                          const litryn_text_object_lines *,
                                          litryn_text_object_reach_fn reach, void *user,
                                          litryn_text_object_place *out);
/* An `x` and `y` nudge in layout units, of either sign: its magnitude rounded as any length's is,
 * so a nudge and its opposite are exact opposites. */
litryn_result litryn_text_object_nudge(const litryn_quantity_length nudge[2],
                                       litryn_layout_unit out[2]);

#endif
