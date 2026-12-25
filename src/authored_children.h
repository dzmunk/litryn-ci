#ifndef LITRYN_AUTHORED_CHILDREN_H
#define LITRYN_AUTHORED_CHILDREN_H
#include "litryn/authored.h"

/* A zero-initialized cursor for repeated child queries during one read of
 * a live, immutable result. The borrowed leaf is valid only for this result
 * and owner. No reader may outlive its result or cross an update. */
typedef struct litryn_authored_child_reader
{
    const litryn_authored_result *result;
    litryn_authored_handle owner;
    const void *sequence, *leaf;
    size_t first;
} litryn_authored_child_reader;

/* Same bounds and handle checks as litryn_authored_result_child, in any order. */
litryn_result litryn_authored_read_child(const litryn_authored_result *result,
                                         litryn_authored_handle owner, size_t index,
                                         litryn_authored_child_reader *reader,
                                         litryn_authored_handle *out_child);
#endif
