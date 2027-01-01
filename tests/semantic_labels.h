#ifndef LITRYN_SEMANTIC_LABELS_H
#define LITRYN_SEMANTIC_LABELS_H
/* The labels of a semantic index, for a test to read. */
#include "semantic_index.h"
#include "test.h"
#include <stddef.h>

/* The label of an entry of `x`, NUL-ended, until eight others have been asked for; *number (NULL:
 * not asked), where its number stands in it. */
static inline const char *label_numbered(const litryn_semantic_index *x,
                                         const litryn_semantic_entry *e,
                                         litryn_semantic_span *number)
{
    static litryn_vector told[8];
    static size_t next;
    litryn_vector *out = &told[next++ % (sizeof(told) / sizeof(*told))];
    CHECK(out->data || litryn_vector_init(out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    out->length = 0;
    CHECK(litryn_semantic_label(x, NULL, e, out, number) == LITRYN_OK &&
          litryn_semantic_labelled(x, e) == (out->length != 0) &&
          litryn_vector_append(out, "", 1) == LITRYN_OK);
    return out->data;
}

static inline const char *label_of(const litryn_semantic_index *x, const litryn_semantic_entry *e)
{
    return label_numbered(x, e, NULL);
}
#endif
