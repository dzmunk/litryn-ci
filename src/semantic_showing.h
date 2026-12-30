#ifndef LITRYN_SEMANTIC_SHOWING_H
#define LITRYN_SEMANTIC_SHOWING_H
#include "semantic_index.h"

/* An item of a text as it shows. What it is written with does not say what stands there where it
 * calls a command that makes text, or holds text too deep to read (litryn_semantic_facts_open).
 * Whoever walks it states that here, in the order it stands: each node shown, which brings what the
 * item's facts as written have of that node, once, where it is first shown, and each thing a call
 * made. The facts that come of it take the item's part in an index. */
typedef struct litryn_semantic_showing litryn_semantic_showing;

/* Nothing yet shown of `part`, whose facts are as written; the allocator outlives every holder of
 * the facts made. */
litryn_result litryn_semantic_showing_create(litryn_allocator, const litryn_authored_result *,
                                             const litryn_semantic_part *part,
                                             litryn_semantic_showing **out);
void litryn_semantic_showing_destroy(litryn_semantic_showing *);
/* A node of the source stands here, named `made` where a call put it there. */
litryn_result litryn_semantic_show_node(litryn_semantic_showing *, litryn_authored_handle node,
                                        litryn_semantic_made made);
/* A node in error stands here as its bytes. What the item as written has of it, and of what is
 * written in it but not in a call, counts all the same: the rest of the text is numbered as it
 * would be without the error (LANGUAGE "Problems and their stand-ins"). */
litryn_result litryn_semantic_show_error(litryn_semantic_showing *, litryn_authored_handle node);
/* What is shown from here on is the body of a note shown before, after the item's own text or
 * another such body: the next of them that is of `node`, null for one a call built, and whose mark
 * was named {made.call, made.mark}. */
litryn_result litryn_semantic_show_body(litryn_semantic_showing *, litryn_authored_handle node,
                                        litryn_semantic_made made);
/* How many entries are shown: the next one's place among them. */
size_t litryn_semantic_shown_entries(const litryn_semantic_showing *);
/* The entry shown at `at`, a list item written elsewhere, stands here at nesting depth `level`, in
 * the item shown at `parent` (SIZE_MAX: in none). */
void litryn_semantic_show_nested(litryn_semantic_showing *, size_t at, unsigned level,
                                 size_t parent);
/* What a call built here: an entry, a reference, a picture. Their names are held already
 * (litryn_semantic_show_hold) and their places in the source; story and reading are the index's
 * to say. A list item's parent is the place of an entry shown. */
litryn_result litryn_semantic_show_entry(litryn_semantic_showing *, const litryn_semantic_entry *);
litryn_result litryn_semantic_show_reference(litryn_semantic_showing *,
                                             const litryn_semantic_reference *);
litryn_result litryn_semantic_show_drawing(litryn_semantic_showing *,
                                           const litryn_semantic_drawing *);
/* A call here was not run to its end; its names are held again. */
litryn_result litryn_semantic_show_stopped(litryn_semantic_showing *,
                                           const litryn_semantic_stopped *);
/* `length` bytes held in the facts being made, NUL-ended; "" for none. */
litryn_result litryn_semantic_show_hold(litryn_semantic_showing *, const void *bytes, size_t length,
                                        const char **out);
/* The item's facts as it shows, all of it shown, held once for the caller. */
litryn_result litryn_semantic_showing_finish(litryn_semantic_showing *,
                                             const litryn_semantic_facts **out);
#endif
