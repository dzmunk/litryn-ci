#ifndef LITRYN_NATIVE_PAGE_TARGETS_H
#define LITRYN_NATIVE_PAGE_TARGETS_H

#include "native_presentation.h"

/* What a story's presentation gives the pages it is placed on: each element of the index that a
 * reader goes to, with its first placed line, which references, links, contents and running heads
 * read. */

/* The authored forms a reader accepts in a single walk of the owner chain. */
static inline litryn_u64 litryn_native_form(litryn_authored_core_form form)
{
    _Static_assert(LITRYN_AUTHORED_CORE_LAST < 64, "an authored form must fit the set");
    return (litryn_u64)1 << form;
}

/* What a context stands in (litryn_native_enclosing): a construct's handle, null for none, or the
 * context of one a call built, SIZE_MAX for none. */
typedef struct litryn_native_enclosed
{
    size_t context;
    litryn_authored_handle node;
    size_t generated;
} litryn_native_enclosed;

/* The nearest enclosing construct of the requested forms, authored or generated, of out->context.
 * Contexts are the tree realization made, so this reads what the text really sits in, including
 * text a \\ref generated. `round`: what one that may stand round it was found to stand in, of the
 * same forms; NULL for none. */
litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, litryn_u64 forms,
                                      litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      const litryn_native_enclosed *round,
                                      litryn_native_enclosed *out);

/* The display line of paragraph `paragraph`'s first line; SIZE_MAX for a paragraph of no line, or
 * one left overset. */
size_t litryn_native_paragraph_line(const litryn_text_display_view *, size_t paragraph);
/* The display line of paragraph `paragraph` holding logical position `at`, SIZE_MAX for none. */
size_t litryn_native_logical_line(const litryn_text_display_view *, size_t paragraph, size_t at);

/* The elements of the story's index that have an id or that a contents lists, each with the line it
 * begins on (p's placed, litryn_native_place): whichever command wrote it, and whether it is
 * written or made by a call. What each paragraph begins is kept (p's placed_items): with the last
 * capture `was` and the runs its semantic lists made again (`remade`, ascending; NULL: every chunk
 * made anew), the paragraphs outside those runs keep its items and only the others are read. Then
 * the list is put together from the items, each one's line found through the composition the
 * display holds: no line of the display is read, but under `verify`, where every one is and a
 * difference refused. `counted` gains the paragraphs read (made) and the items kept (copied). */
litryn_result litryn_native_places(litryn_allocator a, litryn_native_presentation *p,
                                   const litryn_text_itemization_view *items,
                                   const litryn_text_display_view *display,
                                   const litryn_live_native_policy *policy,
                                   const litryn_native_presentation *was,
                                   const litryn_vector *remade, bool verify,
                                   litryn_stage_count *counted);
/* p's placed_items made empty. */
litryn_result litryn_native_places_init(litryn_native_presentation *p, litryn_allocator a);

#endif
