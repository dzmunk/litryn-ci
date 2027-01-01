#ifndef LITRYN_NATIVE_TABLE_GRID_H
#define LITRYN_NATIVE_TABLE_GRID_H

#include "layout_unit.h"
#include "typography.h"

/* Tables (LANGUAGE §8). A table's columns resolve against the measure of its story's columns:
 * its width (that measure, `width`, or a share of the measure), then each column a length, a
 * percentage of the table's width or `fr` parts of what the others leave. Every edge is rounded
 * once: the lengths and percentages before it are added exactly, and the rest is scaled by the `fr`
 * parts up to it, so these columns take it exactly; where nothing is left, they have an even share
 * of the table's width. Without an `fr` column the table is as wide as its columns. The measure is
 * what the table's start and end indents leave (LANGUAGE §6 step 4), or the whole column where they
 * leave nothing: the table's `room`, in which `left` places it by its `align`, from the column's
 * left. The remaining shift on a right (positive) or left (negative) page is in `side_offset`. A
 * table whose columns come to more, its `natural` width, has them scaled to the room, and is
 * `narrowed` where that is more than the rounding of the measure's own edges.
 * A grid holds what its columns' edges are read from: its written columns (NULL: each `1fr` wide),
 * what a percentage is of (`width`), the room, the `fr` columns' rest, their parts' common
 * denominator and their parts, and every edge where they are held (`edges`,
 * litryn_native_table_edges). Nothing is held a column unless some option of its columns is
 * written. */
typedef struct litryn_native_table_grid
{
    const litryn_table *table;
    const litryn_table_column *columns;
    const litryn_layout_unit *edges;
    litryn_layout_unit width, room, rest, natural, left, side_offset;
    litryn_u64 lcm, parts;
    bool narrowed;
} litryn_native_table_grid;

/* Table `t`'s, with its `columns`, NULL when no option of theirs is written. */
litryn_result litryn_native_table_columns(const litryn_table *t, const litryn_table_column *columns,
                                          litryn_layout_unit available,
                                          litryn_native_table_grid *g);
litryn_result litryn_native_table_edges(litryn_native_table_grid *g, litryn_layout_unit *edges);
litryn_result litryn_native_table_walk_edges(const litryn_native_table_grid *g, unsigned to,
                                             litryn_layout_unit *edges, litryn_layout_unit *out);

#endif
