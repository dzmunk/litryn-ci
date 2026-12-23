#ifndef LITRYN_PAGE_SEMANTIC_ITEMS_H
#define LITRYN_PAGE_SEMANTIC_ITEMS_H
#include "forward_targets.h"

/* How much each kind's values moved between two pages: one delta per kind, or the pages differ. */
typedef struct litryn_page_item_deltas
{
    bool have[4];
    size_t by[4];
} litryn_page_item_deltas;

/* Where a walk forward through a snapshot's items stands (litryn_page_items_range), and
 * the last range's end. */
typedef struct litryn_page_item_walk
{
    litryn_text_cursor at;
    size_t last;
} litryn_page_item_walk;

/* Which ends of target t a mapping's text holds: 1 its start, 2 its end. */
unsigned litryn_page_item_ends(const litryn_forward_target *t, size_t start, size_t length);

/* A page's items: the item ending just before `low` (a hard line's break coverage reads it)
 * through the last starting before `high`. */
void litryn_page_items_range(const litryn_evaluated_snapshot *s, litryn_page_item_walk *w,
                             size_t low, size_t high, size_t *first, size_t *end);

/* Compare the two item ranges and extend their common displacements.
 * Matching output never authorizes an edit. */
bool litryn_page_items_equal(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                             size_t lo, size_t hi, size_t from, const litryn_evaluated_snapshot *ps,
                             const litryn_forward_targets *pt, size_t plo, size_t phi, size_t pfrom,
                             litryn_page_item_deltas *d);

/* Matching lines already prove relative paragraph positions. Compare
 * the paragraphs that also supply markers, extending the item deltas. */
bool litryn_page_markers_equal(const litryn_evaluated_snapshot *s, const litryn_forward_targets *t,
                               size_t first, const litryn_evaluated_snapshot *ps,
                               const litryn_forward_targets *pt, size_t former, size_t count,
                               litryn_page_item_deltas *d, size_t *compared);

#endif
