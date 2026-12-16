#ifndef LITRYN_AUTHORED_TABLE_H
#define LITRYN_AUTHORED_TABLE_H

#include "litryn/vector.h"

/* Stack-owned descriptor. Allocation belongs to authored_table.c; block access is restricted to
 * storage readers. Appended records stay at stable addresses until destruction; no per-record
 * allocation. */
typedef struct litryn_authored_table
{
    litryn_vector blocks; /* litryn_authored_block * */
    litryn_allocator allocator;
    size_t entry_size;
    size_t alignment;
    size_t count;
} litryn_authored_table;

litryn_result litryn_authored_table_init(litryn_authored_table *table, litryn_allocator allocator,
                                         size_t entry_size, size_t alignment);
void litryn_authored_table_destroy(litryn_authored_table *table);
litryn_result litryn_authored_table_append(litryn_authored_table *table, const void *entry);
const void *litryn_authored_table_get(const litryn_authored_table *table, size_t index);
bool litryn_authored_table_is_valid(const litryn_authored_table *table);

#endif
