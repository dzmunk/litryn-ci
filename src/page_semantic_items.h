#ifndef LITRYN_PAGE_SEMANTIC_ITEMS_H
#define LITRYN_PAGE_SEMANTIC_ITEMS_H
#include "forward_targets.h"

/* How much each kind's values moved between two pages: one delta per kind, or the pages differ. */
typedef struct litryn_page_item_deltas
{
    bool have[4];
    size_t by[4];
} litryn_page_item_deltas;

/* Compare the two item ranges and extend their common displacements.
 * Matching output never authorizes an edit. */
bool litryn_page_items_equal(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                             size_t lo, size_t hi, size_t from, const litryn_evaluated_snapshot *ps,
                             const litryn_forward_targets *pt, size_t plo, size_t phi, size_t pfrom,
                             litryn_page_item_deltas *d);

#endif
