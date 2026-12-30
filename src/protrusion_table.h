#ifndef LITRYN_PROTRUSION_TABLE_H
#define LITRYN_PROTRUSION_TABLE_H

#include "litryn/types.h"
#include "litryn/vector.h"
#include <stdbool.h>

/* A `protrusion-amounts` table (LANGUAGE §6): what a line edge hangs for the one scalar its edge
 * cluster displays, at the line's physical left and right, in thousandths of the cluster's
 * unexpanded advance (0 to 1000), or LITRYN_PROTRUSION_UNSET where the table leaves that side to
 * the face's own data and microtype's amounts. A settled table lists each scalar once, in
 * ascending order, and sets at least one side of each. */
#define LITRYN_PROTRUSION_UNSET 0xffffu

typedef struct litryn_protrusion_amount
{
    litryn_u32 scalar;
    unsigned short left, right;
} litryn_protrusion_amount;

/* Settles amounts as written, entry by entry and scalar by scalar: a later one sets each side it
 * writes over an earlier one for the same scalar. Sorts in place, with `scratch` as long, by a
 * stable merge in n log n steps, and returns the settled count. */
size_t litryn_protrusion_settle(litryn_protrusion_amount *amounts,
                                litryn_protrusion_amount *scratch, size_t count);

/* A settled table's content digest, never 0: a composition spec names its table by it, so equal
 * tables have equal digests in every store and generation. */
litryn_u64 litryn_protrusion_digest(const litryn_protrusion_amount *amounts, size_t count);

/* Content-addressed settled tables: each distinct table once, found by its digest. Two tables of
 * one digest cannot both be held (litryn_protrusion_intern refuses the second), so a digest names
 * exactly one table in a store. A store only grows. */
typedef struct litryn_protrusion_tables
{
    litryn_allocator allocator;
    litryn_vector lists;   /* First amount, count and digest, by ascending digest. */
    litryn_vector amounts; /* litryn_protrusion_amount, each list's in order. */
} litryn_protrusion_tables;

litryn_result litryn_protrusion_tables_init(litryn_protrusion_tables *tables,
                                            litryn_allocator allocator);
void litryn_protrusion_tables_destroy(litryn_protrusion_tables *tables);
/* Holds a settled table, nonempty, and gives its digest: the held equal table's where there is
 * one. LITRYN_ERROR_LIMIT where a different table holds that digest. A failure changes nothing. */
litryn_result litryn_protrusion_intern(litryn_protrusion_tables *tables,
                                       const litryn_protrusion_amount *amounts, size_t count,
                                       litryn_u64 *digest);
/* The table a digest names, borrowed while the store lives and grows not; false (and none) for
 * a digest it does not hold, or a NULL store. */
bool litryn_protrusion_find(const litryn_protrusion_tables *tables, litryn_u64 digest,
                            const litryn_protrusion_amount **amounts, size_t *count);
/* The bytes it holds. */
size_t litryn_protrusion_tables_bytes(const litryn_protrusion_tables *tables);

#endif
