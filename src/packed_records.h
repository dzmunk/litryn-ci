#ifndef LITRYN_PACKED_RECORDS_H
#define LITRYN_PACKED_RECORDS_H
#include "litryn/types.h"
#include "litryn/vector.h"
#include <stddef.h>

/* An array of records of one size, packed: in each block of so many, the words that are the same in
 * every record once, and each other word as a column (record_columns.h). Records next to one
 * another mostly differ in few of their words, and by little. */
#define LITRYN_PACKED_BLOCK 64u

typedef struct litryn_packed_records
{
    litryn_vector words;  /* litryn_u32: the blocks, each from the word `blocks` says on. */
    litryn_vector blocks; /* litryn_u32 */
    size_t size, count;   /* A record's bytes, and how many records. */
} litryn_packed_records;

/* Packs `count` records of `size` bytes, a multiple of four and less than 64 KiB, into an empty
 * (zeroed) `out`, which after a failure is empty again. */
litryn_result litryn_records_pack(litryn_packed_records *out, litryn_allocator allocator,
                                  const void *records, size_t size, size_t count);
/* Record i, one of them, as it was. */
void litryn_packed_record_read(const litryn_packed_records *packed, size_t i, void *out);
void litryn_packed_records_destroy(litryn_packed_records *packed);

#endif
