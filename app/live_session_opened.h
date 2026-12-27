#ifndef LITRYN_LIVE_SESSION_OPENED_H
#define LITRYN_LIVE_SESSION_OPENED_H

#include "live_session_internal.h"

/* The session's source as a change of its text is planned on it: with the literal groups of prose
 * the change writes in opened (src/prose_group.h). The change and what opens them are one
 * transaction, whose places are those of the source as it stands. */
typedef struct litryn_live_opened
{
    litryn_revision now;
    litryn_vector edits; /* What opens them, litryn_source_edit; none where there are none. */
    litryn_planned_revision *planned;
} litryn_live_opened;

/* The groups whose text holds one of `places`, or begins or ends there, opened; the places are
 * ascending. The session's source and syntax stand at the source's next revision until
 * litryn_live_opened_end, which must follow whatever this returns. */
litryn_result litryn_live_opened_start(litryn_live_session *, const size_t *places, size_t count,
                                       litryn_live_opened *out);
void litryn_live_opened_end(litryn_live_opened *);

/* Where a place of the source as it stands is while they are open, and where ranges of it are (a
 * list of litryn_authored_origin), in `out`, which it makes. */
size_t litryn_live_opened_place(const litryn_live_opened *, size_t at);
litryn_result litryn_live_opened_origins(litryn_live_session *, const litryn_live_opened *,
                                         const litryn_vector *origins, litryn_vector *out);

/* The edits planned while they were open, with what opens them, as edits of the source as it
 * stands: in the empty `edits`, what they insert in the empty `bytes`. None where those planned
 * leave the source as it is. With `post`, a place of the source they make, a group they write
 * nothing in and take nothing of stays as it is written, `post` following: no group is opened for
 * nothing, and those that are not are out of the edits that open them. */
litryn_result litryn_live_opened_edits(litryn_live_session *, litryn_live_opened *,
                                       const litryn_source_edit *planned, size_t count,
                                       litryn_authored_edit_post_selection *post,
                                       litryn_vector *edits, litryn_vector *bytes);

/* Those edits made, for `text` typed in the place of `proved` or, without a length, another change
 * there. Where they `open` a group they are one edit for typed text, so that what is typed next
 * goes on in its Undo step, and where they are more than a transaction takes. */
litryn_result litryn_live_opened_apply(litryn_live_session *, litryn_live_edit_target,
                                       const native_selection *proved, const void *text,
                                       size_t length, const litryn_vector *edits, bool opens,
                                       litryn_authored_edit_post_selection *post,
                                       litryn_live_update *out);

/* The items out of their lists that `places` of the source stand in (EDITING "Enter in a heading or
 * a list item"), the places ascending, with `starts` only from the start of an item's words: what
 * makes them so in the empty `edits` and `bytes`, and whether that `opens` a group. *found is false
 * where a place stands in no item, or not there. *post is the caret of the one place, else
 * nothing. */
litryn_result litryn_live_items_left(litryn_live_session *, const size_t *places, size_t count,
                                     bool starts, litryn_vector *edits, litryn_vector *bytes,
                                     litryn_authored_edit_post_selection *post, bool *found,
                                     bool *opens);

/* A change that writes markup and reads no text of a literal group, planned on the source as it
 * stands: made with what opens the groups of prose it writes in, or takes the delimiters of. */
typedef struct litryn_live_rounds
{
    const litryn_source_edit *made; /* The edits of both, */
    size_t count;
    const litryn_source_edit *planned; /* those of the change alone, */
    size_t planned_count;
    litryn_vector open; /* and those of the groups; none where there are none. */
    litryn_vector edits, bytes;
} litryn_live_rounds;

/* The planned edits must live as long as *out, which litryn_live_rounds_destroy frees whatever
 * this returns. */
litryn_result litryn_live_rounds_make(litryn_live_session *, const litryn_source_edit *planned,
                                      size_t count, litryn_live_rounds *out);
/* The selection *post in the source that the planned edits make, taken to the one made. */
void litryn_live_rounds_post(const litryn_live_rounds *, litryn_authored_edit_post_selection *post);
void litryn_live_rounds_destroy(litryn_live_rounds *);

/* The planned edits made so, for `text` typed in the place of `proved` or another change there;
 * *post is moved with them. */
litryn_result litryn_live_rounds_apply(litryn_live_session *, litryn_live_edit_target,
                                       const native_selection *proved, const void *text,
                                       size_t length, const litryn_source_edit *planned,
                                       size_t count, litryn_authored_edit_post_selection *post,
                                       litryn_live_update *out);

/* Whether a plan writes a literal group's delimiter again, as a body's closer that moves: another
 * planner's then, which opens the group. */
litryn_result litryn_live_group_copied(const litryn_authored_text_edit_plan *, bool *out);

#endif
