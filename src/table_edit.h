#ifndef LITRYN_TABLE_EDIT_H
#define LITRYN_TABLE_EDIT_H

#include "document_config.h"

/* A table's cells joined (LANGUAGE §8, "Tables") as one source edit: the cells of the smallest
 * rectangle of the table's grid holding the cell at byte `first` and the one at byte `last`, and
 * every cell spanning into it, become its top-left cell, written `\cell(…, span: w, row-span: h)`
 * with its other options kept, what the others hold after its own in reading order, a blank line
 * apart; the others go, each with the `|` before it (or, first in its row, after it). Refused:
 * bytes in no one table's cells, a rectangle of one cell, a row left with no cell of its own, a
 * part of a row that is neither text nor one `\cell`, a span not written as a whole number, a
 * comment among the bytes that move or go, another file's bytes, or a table with issues.
 * `compact` writes a new option list as `span:2`, else `span: 2`; the rows' line ending is kept.
 * The edit's insertion points into *bytes. No evaluation or commitment. */
litryn_result litryn_table_join_plan(litryn_allocator, const litryn_source *, litryn_source_id,
                                     litryn_u64 revision, const litryn_authored_result *,
                                     size_t first, size_t last, bool compact, litryn_vector *bytes,
                                     litryn_source_edit *out);

#endif
