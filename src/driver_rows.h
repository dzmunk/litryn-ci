#ifndef LITRYN_DRIVER_ROWS_H
#define LITRYN_DRIVER_ROWS_H
#include "chunk_driver.h"
#include "edit_map.h"

/* A driver stage with one chunk per row. Space zero counts the rows, every
 * other space what the stage says of each. A reader finds in them what is
 * before a row, and the row something is in, as in every sequence
 * (litryn_driver_sequence_bases, litryn_driver_sequence_find). A change replaces
 * nonempty ranges of the last sequence. Chunks outside them can move but
 * retain their names. Only the driver decides when a prefix has settled. */
typedef struct litryn_rows
{
    litryn_driver_sequence *sequence;
    litryn_u64 names;
} litryn_rows;

typedef struct litryn_row_writer litryn_row_writer;

typedef struct litryn_row_stage
{
    litryn_allocator scratch, store;
    size_t count, prefix_size;
    const void *initial;
    const litryn_driver_records *records;
    /* user, ids, shape, equal and verify. Rows have no named reads. */
    litryn_driver_stage stage;
    /* Emit exactly length rows starting at first, in current numbering.
     * The prefix is bytes and need not be aligned. */
    litryn_result (*make)(void *user, litryn_row_writer *writer, size_t first, size_t length,
                          const void *prefix);
} litryn_row_stage;

/* One row, which counts one in space zero. */
litryn_result litryn_row_emit(litryn_row_writer *writer, const void *record,
                              const size_t count[LITRYN_DRIVER_SPACES], litryn_u64 flags,
                              const void *prefix);
/* With last, remade (optional) receives the edit ranges including any rows
 * reached by prefix changes. Without last the stage builds every row. */
litryn_result litryn_rows_build(const litryn_row_stage *stage, const litryn_rows *last,
                                const litryn_edit_range *changes, size_t count,
                                litryn_vector *remade, litryn_stage_count *work, litryn_rows *out);
/* Trim the edges of a replacement to rows that are other than the one at
 * the corresponding position, as the stage's equal says of two rows. Keep
 * the input interval, which now begins at first after accounting for all
 * preceding replacements. */
typedef litryn_result (*litryn_row_equal_fn)(void *user, const litryn_driver_chunk *,
                                             const litryn_driver_chunk *, bool *equal);
litryn_result litryn_rows_tighten(const litryn_rows *last, const litryn_rows *rows,
                                  litryn_row_equal_fn equal, void *user, litryn_edit_range input,
                                  size_t first, litryn_edit_range *remade);
/* Two passes can each have an edit from the same base. Return changes from
 * a to b by excluding only the intervals both kept from the base. Both
 * lists are ordered edits of nonempty base ranges, as made by rows_build.
 * A pure insertion can be returned. Its caller must include a neighbour
 * or build whole when there is no previous row to name. */
litryn_result litryn_rows_between(const litryn_edit_range *a, size_t na, const litryn_edit_range *b,
                                  size_t nb, litryn_vector *changes);
#endif
