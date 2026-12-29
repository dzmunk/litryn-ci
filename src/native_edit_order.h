#ifndef LITRYN_NATIVE_EDIT_ORDER_H
#define LITRYN_NATIVE_EDIT_ORDER_H
#include "litryn/vector.h"
#include "native_edit.h"

typedef bool (*litryn_edit_before_fn)(const void *context, const void *x, const void *y);
litryn_result litryn_edit_run_sort(litryn_allocator, void *, size_t, size_t, size_t,
                                   litryn_edit_before_fn, const void *);

/* The orders an index keeps its cells in beside their own, that they are painted in: by target and
 * by navigation group, in each by their places in the text. */
typedef enum litryn_edit_order_kind
{
    LITRYN_EDIT_BY_TARGET,
    LITRYN_EDIT_BY_GROUP,
    LITRYN_EDIT_ORDERS
} litryn_edit_order_kind;

/* Whether cell b, painted next after a, follows it in both orders too, ending no earlier in the
 * text where they are of one group. */
bool litryn_edit_follows(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b);
/* Whether each target's cells that follow one another in it, of `count` painted in turn, stand
 * clear of each other: cells of its text, of one group, none beginning before the one before it
 * ends. A broken formula's pieces on its earlier lines stand for its own cell and are passed over.
 */
bool litryn_edit_cells_clear(const litryn_native_edit_cell *cells, size_t count);

/* Cells [first, end) of a segment, each following the one before it (litryn_edit_follows). */
typedef struct litryn_edit_run
{
    size_t segment, first, end;
} litryn_edit_run;

/* Consecutive cells of a segment that stand one after another in an order too, up to where the
 * next piece begins. */
typedef struct litryn_edit_piece
{
    size_t rank;           /* The position in the order of its first cell, */
    size_t segment, first; /* and which that is: its segment, and its number there. */
    size_t reach;          /* By group: where the furthest of its group's cells before it ends. */
} litryn_edit_piece;

/* One of an index's orders: its pieces in turn (by group each of one group) and one past them where
 * the cells end. No piece: the order is the cells' own, and by group their ends keep it too. */
typedef struct litryn_edit_order
{
    litryn_vector pieces;
} litryn_edit_order;

/* An order of the segments' cells, given as runs in the order they are painted in: the runs merged
 * by their first cells, so that an order few pieces make up is found by reading a few cells of
 * each. */
litryn_result litryn_edit_order_make(litryn_allocator, const litryn_native_edit_segment *,
                                     const litryn_edit_run *, size_t count, litryn_edit_order_kind,
                                     litryn_edit_order *);
/* By target, of `count` segments: litryn_edit_cells_clear where the order goes on in another piece,
 * or segment. */
bool litryn_edit_order_clear(const litryn_edit_order *, const litryn_native_edit_segment *,
                             size_t count);
/* The number of the cell at position i. `near`, where given, is the piece the last one asked for
 * was found in: positions read in turn are found without a search. */
size_t litryn_edit_order_cell(const litryn_edit_order *, const litryn_native_edit_segment *,
                              size_t i, size_t *near);
/* By group: where the furthest of the cells up to position i in the group of the one there ends. */
size_t litryn_edit_order_reach(const litryn_edit_order *, const litryn_native_edit_segment *,
                               size_t i);
/* By target, of `cells` cells in `count` segments: the position of the first cell of target t, or
 * of the next target that has one. */
size_t litryn_edit_order_target(const litryn_edit_order *, const litryn_native_edit_segment *,
                                size_t count, size_t t, size_t cells);
#endif
