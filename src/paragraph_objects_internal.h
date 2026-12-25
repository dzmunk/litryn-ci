#ifndef LITRYN_PARAGRAPH_OBJECTS_INTERNAL_H
#define LITRYN_PARAGRAPH_OBJECTS_INTERNAL_H
#include "paragraph_reuse_internal.h"

/* The text's own objects with a wrap while the text is set (litryn_paragraph_flow.objects), for the
 * composer that places them (paragraph_objects.c) and for a local edit's walk, which takes from the
 * last generation those of the text it keeps (paragraph_objects_walk.c). */

/* A keep group placed, or those a walk moved together: what it was placed from, and how far the
 * text up to it asked. A walk's first is all the text it holds before what it places. */
typedef struct litryn_object_mark
{
    litryn_optimizer_group from;
    litryn_paragraph_depth asked;
    size_t held_region; /* The result's then. */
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

/* In a walk (paragraph_walk.c), of the text it holds before its splice_start: the mark of it all;
 * and for a block that reaches it, the first keep group there that could have met the block, or
 * splice_start. */
litryn_object_mark litryn_optimizer_held_asked(const litryn_optimizer_builder *);
size_t litryn_optimizer_held_reached(const litryn_optimizer_builder *,
                                     const litryn_paragraph_wrap *);
/* Where a line it holds stands now. */
litryn_paragraph_flow_line litryn_optimizer_held_line(const litryn_optimizer_builder *,
                                                      size_t line);

/* The last generation's objects as a walk takes them, zero before its beginning. */
typedef struct litryn_objects_walk
{
    litryn_vector objects; /* litryn_paragraph_object, named as the text is now. */
    litryn_vector folds;   /* One each: what it and all after it, or before it, come to. */
} litryn_objects_walk;

/* Reads the last generation's objects against those the flow has now. *start, the first paragraph
 * the walk is to place, goes back to the first set again around one that is placed elsewhere now or
 * whose own text the walk places. *alike false where the text outside the edited range has others
 * than it had: they are not taken. */
litryn_result litryn_objects_walk_begin(litryn_objects_walk *, litryn_optimizer_builder *,
                                        size_t *start, bool *alike);
void litryn_objects_walk_end(litryn_objects_walk *);
/* The first paragraph to place where that is `start` or one before it: none before it was set again
 * around an object whose own text is placed. */
size_t litryn_objects_walk_start(const litryn_objects_walk *, size_t start);
/* The builder holds the text before its splice_start, and with it that text's objects. */
litryn_result litryn_objects_walk_hold(const litryn_objects_walk *, litryn_optimizer_builder *);
/* The keep groups from *from on, none with an object, moved together and end at *end. */
litryn_result litryn_objects_walk_moved(litryn_optimizer_builder *,
                                        const litryn_optimizer_group *from,
                                        const litryn_optimizer_cursor *end);
/* Where the text from paragraph `now` on starts from the cursor it started from: whether it and its
 * objects stand as they stood. */
bool litryn_objects_walk_stand(const litryn_objects_walk *, const litryn_optimizer_builder *,
                               size_t now);
/* They do: the result has those objects. */
litryn_result litryn_objects_walk_go_on(const litryn_objects_walk *, litryn_optimizer_builder *,
                                        size_t now);
/* Under verify, whether the result has the objects of the generation made from nothing, each where
 * it stands there and placed as it was there. */
bool litryn_objects_walk_equal(const litryn_optimizer_builder *,
                               const litryn_plan_generation *cold);
#endif
