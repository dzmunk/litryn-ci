#ifndef LITRYN_OBJECT_OPTIONS_H
#define LITRYN_OBJECT_OPTIONS_H

#include "document_config.h"

/* What the page shows of an object. */
typedef struct litryn_object_shown
{
    bool free;  /* It stands free of its line of text. */
    bool sized; /* Its own options size what it draws: no path, and no call of a visual command. */
    /* The width and height it, or a figure's picture, is laid out at in text; NULL when it is
     * not. */
    const litryn_quantity_length *size;
    unsigned styled;   /* What its styles give of its text wrap: litryn_publishing_wrap's. */
    const char *align; /* Its align word when it writes none; NULL for `center`. */
    bool routed;       /* A line whose styles give it a route (litryn_publishing_line_ends). */
} litryn_object_shown;

/* The edits an object's options take, in source order, and the bytes they insert. */
typedef struct litryn_object_edits
{
    litryn_source_edit edits[4];
    size_t count;
    litryn_vector bytes[3];
} litryn_object_edits;

/* The options of `call`, an object written in text or, for its text wrap, on a page, changed as
 * litryn_options_plan writes them (LANGUAGE "Anchored objects", "Text wrap"), each on the call that
 * takes it: a \\figure's width, height, paints and how a line goes on its picture, the alternative
 * text where it is written or is to be (litryn_semantic_described), every other option on the
 * object. `subject`, when given, is its first argument. A `part` is one edge of its `wrap-gap`
 * (litryn_options_edge_side), given without another. The options that go together change together:
 * - the anchor or alignment an object has when it writes none takes the option out;
 * - a new anchor takes out what it does not read: `align` and `span` but above its text or at its
 *   column's top or bottom, `x` and `y` of one that stood free, a wrap in its line;
 * - no wrap takes out its gap and side, and one that keeps text off whole lines its side; `none`,
 *   `both` and no gap, what they are without being written, take the option out, or are written
 *   where the object's styles give another (`shown->styled`);
 * - an image and an artwork's use are sized by one length, so one given takes the other's place;
 * - a line's `from` takes out its `x` and `y`, and either of those its `from`;
 * - a straight line has no turns, so `route: straight` takes out `turn-at` and `corner`, and is
 *   itself taken out, or written where the line's styles give it a route (`shown->routed`);
 * - `label`, which is no option, any value of it an empty label for a line that has none, and none
 *   its label taken out with the options that say where that stands;
 * - a \\group with no box, given one length, takes both, the other in proportion to its size as
 *   shown, and is fitted to that box.
 * An option the same changes name is left as they give it. A value that is not one value, the
 * picture of a figure without one, and what litryn_options_plan refuses refuse. Whether the
 * object takes the option and the value is the language's to say: the edited source has a problem
 * there. No evaluation or commitment; `out` is destroyed whatever the outcome. */
litryn_result litryn_object_options_plan(litryn_allocator, const litryn_source *, litryn_source_id,
                                         litryn_u64 revision, const litryn_authored_result *,
                                         litryn_authored_handle call, const char *subject,
                                         const litryn_option_change *, size_t count,
                                         const litryn_object_shown *, litryn_object_edits *out,
                                         bool compact);

void litryn_object_edits_destroy(litryn_object_edits *);

#endif
