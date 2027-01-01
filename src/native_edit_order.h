#ifndef LITRYN_NATIVE_EDIT_ORDER_H
#define LITRYN_NATIVE_EDIT_ORDER_H
#include "litryn/vector.h"
#include "native_edit.h"

typedef bool (*litryn_edit_before_fn)(const void *context, const void *x, const void *y);
litryn_result litryn_edit_run_sort(litryn_allocator, void *, size_t, size_t, size_t,
                                   litryn_edit_before_fn, const void *);

/* An index keeps its cells in the order they are painted in and in one more: by target, and in each
 * target by their places in the text. A line's cells are put in that order once, when its chunk is
 * made: a line written from right to left, or one with a gap, is painted in another. Below, place i
 * of a chunk or a segment is that of its lines in turn, each line's cells in the order by target.
 */

/* The cell at place i of a segment. */
static inline size_t litryn_edit_place(const litryn_native_edit_segment *s, size_t i)
{
    return s->chunk->places ? s->chunk->places[s->first + i] - s->first : i;
}

/* Whether cell a stands before cell b in the order by target, or beside it, painted before it. */
bool litryn_edit_follows(const litryn_native_edit_cell *a, const litryn_native_edit_cell *b);
/* The cell at each place of `count` painted in turn, no more than a litryn_u32 numbers; NULL where
 * each line's are painted in the order. */
litryn_result litryn_edit_places(litryn_allocator, const litryn_native_edit_cell *cells,
                                 size_t count, litryn_u32 **out);
/* Whether each target's cells that follow one another at the places of `count` stand clear of each
 * other: cells of its text, of one group, none beginning before the one before it ends. A broken
 * formula's pieces on its earlier lines stand for its own cell and are passed over. */
bool litryn_edit_cells_clear(const litryn_native_edit_cell *cells, const litryn_u32 *places,
                             size_t count);

/* Places [first, end) of a segment, each's cell following the one before it (litryn_edit_follows).
 */
typedef struct litryn_edit_run
{
    size_t segment, first, end;
} litryn_edit_run;

/* The cells at places of a segment, one after another in the whole order too, up to where the next
 * piece begins. */
typedef struct litryn_edit_piece
{
    size_t rank;           /* The position in the order of its first cell, */
    size_t segment, first; /* and which that is: its segment, and its place there. */
} litryn_edit_piece;

/* The order by target of an index's cells: its pieces in turn, and one past them where the cells
 * end. No piece: the order is the one the cells are painted in. */
typedef struct litryn_edit_order
{
    litryn_vector pieces;
} litryn_edit_order;

/* The order of the segments' cells, given as the runs of each segment's places in turn: the runs
 * merged by their first cells, so that an order few pieces make up is found by reading a few cells
 * of each. */
litryn_result litryn_edit_order_make(litryn_allocator, const litryn_native_edit_segment *,
                                     const litryn_edit_run *, size_t count, litryn_edit_order *);
/* Of `count` segments: litryn_edit_cells_clear where the order goes on in another piece, or
 * segment. */
bool litryn_edit_order_clear(const litryn_edit_order *, const litryn_native_edit_segment *,
                             size_t count);
/* The number of the cell at position i. `near`, where given, is the piece the last one asked for
 * was found in: positions read in turn are found without a search. */
size_t litryn_edit_order_cell(const litryn_edit_order *, const litryn_native_edit_segment *,
                              size_t i, size_t *near);
/* Of `cells` cells in `count` segments: the position of the first cell of target t, or of the next
 * target that has one. */
size_t litryn_edit_order_target(const litryn_edit_order *, const litryn_native_edit_segment *,
                                size_t count, size_t t, size_t cells);
#endif
