#ifndef LITRYN_NATIVE_PAGE_TARGETS_H
#define LITRYN_NATIVE_PAGE_TARGETS_H

#include "native_presentation.h"

/* What a story's presentation gives the pages it is placed on: the targets a page reference
 * reads (its labels) and each heading's, figure's and table's first placed line, which contents
 * and running heads read; and whether an edited paragraph holds one of them. */

/* The authored forms a reader accepts in a single walk of the owner chain. */
static inline litryn_u64 litryn_native_form(litryn_authored_core_form form)
{
    _Static_assert(LITRYN_AUTHORED_CORE_LAST < 64, "an authored form must fit the set");
    return (litryn_u64)1 << form;
}

/* The nearest enclosing construct of the requested forms, authored or generated: its handle, or
 * its context when a call built it. Contexts are the tree realization made, so this reads what the
 * text really sits in, including text a \\ref generated. */
litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, size_t context,
                                      litryn_u64 forms, litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      litryn_authored_handle *out, size_t *out_generated);

/* The display line of paragraph `paragraph`'s first line; SIZE_MAX for a paragraph of no line, or
 * one left overset. */
size_t litryn_native_paragraph_line(const litryn_text_display_view *, size_t paragraph);
/* The display line of paragraph `paragraph` holding logical position `at`, SIZE_MAX for none. */
size_t litryn_native_logical_line(const litryn_text_display_view *, size_t paragraph, size_t at);

/* A run of a story's paragraphs its semantic lists made again (native_semantics.c): the last
 * capture's paragraphs [was_first, was_end) became [first, first + count). Every paragraph past
 * the runs is the last one's, its chunk taken by reference. */
typedef struct litryn_native_remade
{
    size_t was_first, was_end, first, count;
} litryn_native_remade;

/* The story's labels with each one's first placed line, and the first placed line of each of its
 * headings, figures and tables (p's labels, headings, placed_figures and placed_tables). What each
 * paragraph places is kept (p's placed_items): with the last capture `was` and the runs its
 * semantic lists made again (`remade`, ascending; NULL: every chunk made anew), the paragraphs
 * outside those runs keep its items and only the others are read. Then the lists are put together
 * from the items, each one's line found through the composition the display holds: no line of the
 * display is read, but under `verify`, where every one is and a difference refused. `counted`
 * gains the paragraphs read (made) and the items kept (copied). */
litryn_result litryn_native_places(
    litryn_allocator a, litryn_native_presentation *p, const litryn_text_itemization_view *items,
    const litryn_text_display_view *display, const litryn_authored_result *authored,
    const litryn_live_native_policy *policy, const litryn_native_presentation *was,
    const litryn_vector *remade, bool verify, litryn_stage_count *counted);
/* p's placed_items made empty. */
litryn_result litryn_native_places_init(litryn_native_presentation *p, litryn_allocator a);

/* Whether the text's lines may stand where the first pass set them: the view, driven from the last
 * capture's, made paragraphs again in place alone (`runs`, as litryn_evaluated_paragraph_runs gives
 * them), none of them holding a target. *count of taken->made are the composer's to check: 0 where
 * the text only read what changed elsewhere, and every paragraph is the last one's. */
bool litryn_native_hold_paragraphs(const litryn_native_presentation *was,
                                   const litryn_evaluated_taken *taken, size_t paragraphs,
                                   const litryn_evaluated_run *runs, size_t run_count,
                                   size_t *count);

#endif
