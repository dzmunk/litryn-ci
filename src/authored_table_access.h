#ifndef LITRYN_AUTHORED_TABLE_ACCESS_H
#define LITRYN_AUTHORED_TABLE_ACCESS_H

#include "authored_table.h"
#include <stddef.h>

/* Only authored.c and authored_table.c may include this representation. The
 * bounded block lookup is inline to keep table extraction from adding a call
 * to each canonical node/payload query. Allocation and mutation stay in the
 * table implementation. Returned records borrow the table lifetime. */
#define LITRYN_AUTHORED_BLOCK_CAPACITY 128u
typedef struct litryn_authored_block litryn_authored_block;

struct litryn_authored_block
{
    size_t count;
    size_t allocation_size;
    max_align_t alignment;
    unsigned char data[];
};

static inline const void *litryn_authored_table_lookup(const litryn_authored_table *table,
                                                       size_t index)
{
    size_t block_index;
    size_t entry_index;
    litryn_authored_block *const *blocks;
    litryn_authored_block *block;
    if (table == NULL || index >= table->count)
    {
        return NULL;
    }
    block_index = index / LITRYN_AUTHORED_BLOCK_CAPACITY;
    entry_index = index % LITRYN_AUTHORED_BLOCK_CAPACITY;
    if (block_index >= table->blocks.length)
    {
        return NULL;
    }
    blocks = (litryn_authored_block *const *)table->blocks.data;
    block = blocks[block_index];
    if (block == NULL || entry_index >= block->count)
    {
        return NULL;
    }
    return block->data + entry_index * table->entry_size;
}

#endif
