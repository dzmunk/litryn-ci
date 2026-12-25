#ifndef LITRYN_PARAGRAPH_OBJECTS_INTERNAL_H
#define LITRYN_PARAGRAPH_OBJECTS_INTERNAL_H
#include "paragraph_reuse_internal.h"

/* The text's own objects with a wrap while the text is set (litryn_paragraph_flow.objects), for the
 * composer that places them (paragraph_objects.c) and for a local edit's walk, which takes from the
 * last generation those of the text it keeps (paragraph_objects_walk.c). */

/* A keep group placed, or those a walk moved together or holds as they stood: what it was placed
 * from, and how far the text up to it asked. */
typedef struct litryn_object_mark
{
    litryn_optimizer_group from;
    litryn_paragraph_depth asked;
    size_t held_region; /* The result's then. */
    size_t held;        /* How many paragraphs stand as they stood; zero for any other's. */
} litryn_object_mark;

/* Whether the name (paragraph, at) stands before the other as written. */
static inline bool litryn_object_before(size_t paragraph, size_t at, size_t other, size_t other_at)
{
    return paragraph != other ? paragraph < other : at < other_at;
}

/* Where an object of that name stands or would among those of a list in the order written. */
size_t litryn_optimizer_object_slot(const litryn_vector *objects, size_t paragraph, size_t at);
/* *m is the next group's, raised to the one before it. */
litryn_result litryn_optimizer_mark_put(litryn_optimizer_builder *, litryn_object_mark *m);
/* The builder's flow has the result's blocks. */
void litryn_optimizer_objects_blocks(litryn_optimizer_builder *);
/* Nothing of the text is placed, nor any object: the result has the blocks given alone, and every
 * paragraph starts where the flow gave it. */
void litryn_optimizer_objects_clear(litryn_optimizer_builder *);

/* The end in `region` of the last of the result's first `lines` lines, if it stands there, that has
 * any extent; INT64_MIN for none. */
litryn_layout_unit litryn_optimizer_text_end(const litryn_optimizer_builder *, size_t lines,
                                             size_t region);

/* In a walk (paragraph_walk.c), of the paragraphs [begin, end), whole keep groups it holds as they
 * stood: how far they asked; and for a block that reaches them, the first group that could have met
 * it, or `end`. */
litryn_paragraph_depth litryn_optimizer_held_asked(const litryn_optimizer_builder *, size_t begin,
                                                   size_t end);
size_t litryn_optimizer_held_reached(const litryn_optimizer_builder *, size_t begin, size_t end,
                                     const litryn_paragraph_wrap *);
/* What the group from paragraph `first` on of those the mark holds would be placed from, and the
 * region of the last line before it. */
size_t litryn_optimizer_held_group(const litryn_optimizer_builder *, const litryn_object_mark *,
                                   size_t first, litryn_optimizer_group *);
/* Where a line it holds stands now. */
litryn_paragraph_flow_line litryn_optimizer_held_line(const litryn_optimizer_builder *,
                                                      size_t line);

/* Paragraphs [first, end), whole keep groups, that a walk places whatever stands. */
typedef struct litryn_walk_stop
{
    size_t first, end;
} litryn_walk_stop;

/* The last generation's objects as a walk takes them, zero before its beginning. */
typedef struct litryn_objects_walk
{
    litryn_vector objects; /* litryn_paragraph_object, named as the text is now. */
    litryn_vector folds;   /* One each: what it comes to with others. */
    litryn_vector tried;   /* size_t: the paragraphs of those it found no room for. */
} litryn_objects_walk;

/* Reads the last generation's objects against those the flow has now. *alike false where the text
 * outside the edits has others than it had: they are not taken. */
litryn_result litryn_objects_walk_begin(litryn_objects_walk *, litryn_optimizer_builder *,
                                        bool *alike);
void litryn_objects_walk_end(litryn_objects_walk *);
/* The first paragraph to place where that is `start` or one before it: none before it was set again
 * around an object whose own text is placed. */
size_t litryn_objects_walk_start(const litryn_objects_walk *, size_t start);
/* Appends the text to place for each object that goes elsewhere now, that may find room now, or
 * that text had set again which may have read a region that is other: none before paragraph `rooms`
 * had.
 */
litryn_result litryn_objects_walk_stops(const litryn_objects_walk *,
                                        const litryn_optimizer_builder *, size_t rooms,
                                        litryn_vector *stops);
/* The walk's stops are known: between two it takes the objects together or not at all. */
void litryn_objects_walk_fold(litryn_objects_walk *, const litryn_walk_stop *stops, size_t count);
/* Where the paragraphs [now, to) between two stops start from the cursor they started from: whether
 * they and their objects stand as they stood. */
bool litryn_objects_walk_stand(const litryn_objects_walk *, const litryn_optimizer_builder *,
                               size_t now, size_t to);
/* They do: the result has those objects. The builder's cursor is where they start. */
litryn_result litryn_objects_walk_hold(const litryn_objects_walk *, litryn_optimizer_builder *,
                                       size_t now, size_t to);
/* The keep groups from *from on, none with an object, moved together and end at *end. */
litryn_result litryn_objects_walk_moved(litryn_optimizer_builder *,
                                        const litryn_optimizer_group *from,
                                        const litryn_optimizer_cursor *end);
/* Under verify, whether the result has the objects of the generation made from nothing, each where
 * it stands there and placed as it was there. */
bool litryn_objects_walk_equal(const litryn_optimizer_builder *,
                               const litryn_plan_generation *cold);
#endif
