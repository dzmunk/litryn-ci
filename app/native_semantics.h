#ifndef LITRYN_NATIVE_SEMANTICS_H
#define LITRYN_NATIVE_SEMANTICS_H
#include "native_presentation.h"
#include <stdbool.h>

/* A story's semantic lists: what its text is and where it goes when followed, for the tagged
 * output, each paragraph's records a chunk of the realization's. */

/* The lists of the story `p` presents, made from the story's last capture `was` (*taken) by the
 * driver where this capture's view took that capture's but for the chunks it made again, or the
 * range it made again in place of the last one's; otherwise read whole. */
litryn_result litryn_native_semantics_collect(litryn_allocator a, litryn_native_presentation *p,
                                              const litryn_document_result *document,
                                              const litryn_source *source,
                                              const litryn_authored_result *authored,
                                              const litryn_live_native_policy *policy,
                                              const litryn_native_presentation *was, bool *taken);

/* The oracle: two presentations' semantic lists equal, chunk sequences included. */
bool litryn_native_semantics_equal(const litryn_native_presentation *x,
                                   const litryn_native_presentation *y);

/* The story's semantic lists but its tags, as litryn_native_semantics_collect makes them. */
#define LITRYN_NATIVE_SEMANTIC_VECTORS(X) \
    X(links); \
    X(formulas); \
    X(spans); \
    X(labels); \
    X(headings); \
    X(placed_tables); \
    X(placed_figures); \
    X(semantic_bytes); \
    X(line_tags); \
    X(paragraph_tags)
#endif
