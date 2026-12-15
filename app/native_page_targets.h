#ifndef LITRYN_NATIVE_PAGE_TARGETS_H
#define LITRYN_NATIVE_PAGE_TARGETS_H

#include "native_presentation.h"

/* What a story's presentation gives the pages it is placed on: the targets a page reference
 * reads (its labels) and each heading's, figure's and table's first placed line, which contents
 * and running heads read; and whether an edited paragraph holds one of them. */

/* The nearest enclosing construct of one of the two forms, authored or generated: its handle, or
 * its context when a call built it. Contexts are the tree realization made, so this reads what the
 * text really sits in, including text a \\ref generated. */
litryn_result litryn_native_enclosing(const litryn_typography_result *typography,
                                      const litryn_authored_result *authored, size_t context,
                                      litryn_authored_core_form first,
                                      litryn_authored_core_form second,
                                      litryn_typography_semantic generated_first,
                                      litryn_typography_semantic generated_second,
                                      litryn_authored_handle *out, size_t *out_generated);

/* The id a placed heading, figure or table carries, its index entry's or, generated, its
 * typography context's, as where references to it go: its first line, held once in `p`'s names. */
litryn_result litryn_native_add_label(litryn_native_presentation *p,
                                      const litryn_typography_result *typography,
                                      const litryn_semantic_entry *entry, size_t generated,
                                      size_t line);

/* A figure's label written in a margin note in its line (LANGUAGE §5): set on the line holding
 * its object, which reads its page, as a figure on lines of its own is on its first line. */
litryn_result litryn_native_margin_labels(litryn_native_presentation *p,
                                          const litryn_text_itemization_view *items,
                                          const litryn_text_display_view *display,
                                          const litryn_authored_result *authored,
                                          const litryn_semantic_index *index);

/* Each heading's, figure's or table's (`form`) first placed line (litryn_native_heading), for
 * running heads and contents page numbers: found by the construct the paragraph sits in, as labels
 * are, and named by its rank among the story's entries of the index its text read. A table's first
 * line is its caption's when written above its rows. */
litryn_result litryn_native_placed_entries(litryn_vector *out, litryn_authored_core_form form,
                                           const litryn_text_itemization_view *items,
                                           const litryn_text_display_view *display,
                                           const litryn_authored_result *authored,
                                           const litryn_live_native_policy *policy);

/* Whether a target of a story's last capture stands on a line of paragraph `p`. */
litryn_result litryn_native_labelled(const litryn_native_presentation *was, size_t p, bool *found);

#endif
