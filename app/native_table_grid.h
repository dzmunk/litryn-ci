#ifndef LITRYN_NATIVE_TABLE_GRID_H
#define LITRYN_NATIVE_TABLE_GRID_H

#include "layout_unit.h"
#include "typography.h"

/* Tables (LANGUAGE §8). A table's columns resolve against the measure of its story's columns:
 * its width (that measure, `width`, or a share of the measure), then each column a length, a
 * percentage of the table's width (rounded once) or `fr` parts of what the others leave. The `fr`
 * columns take that rest exactly: each one's edge is the rest scaled by the parts up to it,
 * rounded once, so they sum to it. Without an `fr` column the table is as wide as its columns.
 * The measure is what the table's start and end indents leave (LANGUAGE §6 step 4); `left`
 * places it there by its `align`, from the column's left. The remaining shift
 * on a right (positive) or left (negative) page is in `side_offset`. `fits` false: wider than that.
 * A grid holds what its columns' edges are read from: its written columns (NULL: each `1fr` wide),
 * the table's width, the `fr` columns' rest, their parts' common denominator and their parts, and
 * every edge where they are held (`edges`, litryn_native_table_edges). Nothing is held a column
 * unless some option of its columns is written. */
typedef struct litryn_native_table_grid
{
    const litryn_table *table;
    const litryn_table_column *columns;
    const litryn_layout_unit *edges;
    litryn_layout_unit width, rest, left, side_offset;
    litryn_u64 lcm, parts;
    bool fits;
} litryn_native_table_grid;

/* Table `t`'s, with its `columns`, NULL when no option of theirs is written. */
litryn_result litryn_native_table_columns(const litryn_table *t, const litryn_table_column *columns,
                                          litryn_layout_unit available,
                                          litryn_native_table_grid *g);
litryn_result litryn_native_table_edges(litryn_native_table_grid *g, litryn_layout_unit *edges);
litryn_result litryn_native_table_walk_edges(const litryn_native_table_grid *g, unsigned to,
                                             litryn_layout_unit *edges, litryn_layout_unit *out);

#endif
