#ifndef LITRYN_SNAPSHOT_UNITS_H
#define LITRYN_SNAPSHOT_UNITS_H
#include "evaluated_html.h"

/* One target unit per capture row, one segment per block of their shared
 * sequence. Ends are the row numbers just beyond the blocks. */
struct litryn_snapshot_written
{
    litryn_allocator allocator;
    size_t references;
    litryn_vector segments, ends;
    litryn_section_list list;
};

/* Write a remade row into one unit, returning a reference on success. */
typedef litryn_result (*litryn_snapshot_row_fn)(void *user, size_t row, litryn_section_unit **out);

/* Keep exactly the slices the driver supplies. A new block holds its new
 * and its retained units alike. With last, remade is from that capture. */
litryn_result litryn_snapshot_write_rows(litryn_allocator a, const litryn_rows *rows,
                                         const litryn_snapshot_written *last,
                                         const litryn_vector *remade, litryn_snapshot_row_fn write,
                                         void *user, size_t limit, litryn_stage_count *work,
                                         litryn_snapshot_written **out);
#endif
