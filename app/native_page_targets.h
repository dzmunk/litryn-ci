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

/* A run of a story's paragraphs its semantic lists made again (native_semantics.c): the last
 * capture's paragraphs [was_first, was_end) became [first, first + count). Every paragraph past
 * the runs is the last one's, its chunk taken by reference. */
typedef struct litryn_native_remade
{
    size_t was_first, was_end, first, count;
} litryn_native_remade;

/* The story's labels with each one's first placed line, and the first placed line of each of its
 * headings, figures and tables (p's labels, headings, placed_figures and placed_tables), read page
 * by page: each page's in placed_pages and placed_items, its lines relative to its first. A page
 * whose lines are a page of the last capture `was` (its line chunk's id), with the paragraphs it
 * starts the semantic lists took from that page's unmade (none in a run of `remade`, ascending;
 * NULL: every chunk made anew), takes that page's; every other page is read from its lines. Then
 * the lists are put together from the pages, in time linear in the pages and what they place;
 * with `verify` they are compared with the walk of every line (litryn_native_places_whole), a
 * difference refused. *by_page false, nothing made, where the display's lines do not stand in
 * their paragraphs' order page after page: the caller walks every line. `counted` gains the pages
 * read (made), the places taken (copied), and the lines read and runs of pages taken (walked). */
/* p's placed_pages and placed_items made empty. */
litryn_result litryn_native_page_places_init(litryn_native_presentation *p, litryn_allocator a);
litryn_result litryn_native_page_places(
    litryn_allocator a, litryn_native_presentation *p, const litryn_text_itemization_view *items,
    const litryn_text_display_view *display, const litryn_authored_result *authored,
    const litryn_live_native_policy *policy, const litryn_native_presentation *was,
    const litryn_vector *remade, bool verify, litryn_stage_count *counted, bool *by_page);

/* The same lists made by walking every line of `p`'s display, appended to `out`'s (p itself, or
 * an oracle's): each paragraph's labels (read from p's semantic lists) on its first placed line,
 * then each margin figure's on the line holding its object; each heading's, figure's and table's
 * first placed line. */
litryn_result litryn_native_places_whole(const litryn_native_presentation *p,
                                         litryn_native_presentation *out,
                                         const litryn_text_itemization_view *items,
                                         const litryn_text_display_view *display,
                                         const litryn_authored_result *authored,
                                         const litryn_live_native_policy *policy);

/* How many of taken->made the composer must check to hold the first pass.
 * Zero refuses the hold, including a target in any of those paragraphs. */
litryn_result litryn_native_hold_paragraphs(const litryn_native_presentation *was,
                                            const litryn_evaluated_taken *taken, size_t paragraphs,
                                            const litryn_evaluated_run *runs, size_t run_count,
                                            size_t *count);

#endif
