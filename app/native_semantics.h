#ifndef LITRYN_NATIVE_SEMANTICS_H
#define LITRYN_NATIVE_SEMANTICS_H
#include "native_presentation.h"
#include <stdbool.h>

/* A story's semantic lists: what its text is and where it goes when followed, for the tagged
 * output, each paragraph's records a chunk of the realization's. */

/* The lists of the story `p` presents, made from the story's last capture `was` (*taken) by the
 * driver where this capture's view took that capture's but for the chunks it made again, or the
 * runs it made again in place of the last one's; otherwise read whole. `counted` gains the
 * paragraphs read (made), those taken (copied) and the display lines walked. */
litryn_result litryn_native_semantics_collect(litryn_allocator a, litryn_native_presentation *p,
                                              const litryn_document_result *document,
                                              const litryn_source *source,
                                              const litryn_authored_result *authored,
                                              const litryn_live_native_policy *policy,
                                              const litryn_native_presentation *was, bool *taken,
                                              litryn_stage_count *counted);

/* The oracle: two presentations' placed elements equal, and their semantic lists'
 * chunks, records included. */
bool litryn_native_semantics_equal(const litryn_native_presentation *x,
                                   const litryn_native_presentation *y);

/* A story's semantic lists whole, as the story numbers them, for its tagged output: its tags,
 * links, spans, formulas, Notes (litryn_native_semantics.c's) and the bytes their offsets index;
 * per paragraph its own tag; per display line its tag; and the story's language in the bytes.
 * Links' labels point into the presentation's chunks: valid while it lives. */
typedef struct litryn_native_semantic_lists
{
    litryn_vector tags, links, spans, formulas, notes, bytes;
    litryn_vector paragraph_tags, line_tags;
    size_t language, language_length;
} litryn_native_semantic_lists;

void litryn_native_semantic_lists_destroy(litryn_native_semantic_lists *);
/* The lists of `p`'s chunks, each record numbered as the story numbers it, with the lines' tags
 * and the figures' boxes read from its display: a walk of every chunk and line, for output. */
litryn_result litryn_native_semantics_lists(litryn_allocator, const litryn_native_presentation *p,
                                            litryn_native_semantic_lists *out);
/* The figures' boxes in the lists of a text, read again from `p`, the same composition with other
 * pages exact: a figure on a pending page has no place yet. */
litryn_result litryn_native_semantics_boxes(const litryn_native_presentation *p,
                                            litryn_native_semantic_lists *lists);
/* The oracle of the chunks' relative records: the lists read whole into `p`'s window, never
 * sealed (as with no chunks), and so numbered as the story numbers them. */
litryn_result litryn_native_semantics_flat(litryn_allocator, litryn_native_presentation *p,
                                           const litryn_document_result *document,
                                           const litryn_source *source,
                                           const litryn_authored_result *authored,
                                           const litryn_live_native_policy *policy,
                                           litryn_native_semantic_lists *out);
bool litryn_native_semantic_lists_equal(const litryn_native_semantic_lists *x,
                                        const litryn_native_semantic_lists *y);

/* Each of the story's links' labels in order, "" for one with none: only the chunks that hold
 * links are read. */
typedef litryn_result (*litryn_native_label_visit)(void *user, const char *label);
litryn_result litryn_native_semantics_link_labels(const litryn_native_presentation *,
                                                  litryn_native_label_visit, void *user);

/* The vectors litryn_native_semantics_collect makes in a presentation: the window of its walk
 * (empty once sealed in chunks), and its placed elements. */
#define LITRYN_NATIVE_SEMANTIC_VECTORS(X) \
    X(links); \
    X(formulas); \
    X(spans); \
    X(placed); \
    X(placed_items); \
    X(semantic_bytes); \
    X(paragraph_tags)
#endif
