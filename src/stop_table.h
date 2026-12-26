#ifndef LITRYN_STOP_TABLE_H
#define LITRYN_STOP_TABLE_H

#include "gradient.h"
#include "litryn/vector.h"
#include "quantity.h"

/* Shared dash and gradient stop lists (LANGUAGE §5): each distinct list once, named by a handle
 * that stays while its table lives, so records hold, copy and compare handles, not elements: two
 * handles of one kind in one table are equal exactly when their lists are. Handle zero is the empty
 * list in every table. A table only grows, and a failure leaves every handle as it was. A list has
 * any number of elements. */
typedef struct litryn_stop_lists
{
    litryn_vector lists;    /* Each list's first element, count and hash. */
    litryn_vector elements; /* Each list's, in order. */
    size_t *slots;          /* Open addressing by hash: a list's index plus one, zero for empty. */
    size_t slot_count;      /* Zero or a power of two, kept at most half full. */
} litryn_stop_lists;

typedef struct litryn_stop_table
{
    litryn_allocator allocator;
    litryn_stop_lists dashes; /* litryn_quantity_length, on and off alternately. */
    litryn_stop_lists stops;  /* litryn_gradient_stop, a gradient's in order. */
} litryn_stop_table;

litryn_result litryn_stop_table_init(litryn_stop_table *table, litryn_allocator allocator);
void litryn_stop_table_destroy(litryn_stop_table *table);
/* The bytes it holds. */
size_t litryn_stop_table_bytes(const litryn_stop_table *table);

/* The handle of a dash's `count` lengths: an equal list's, else a new one; zero for none. */
litryn_result litryn_stop_table_intern_dash(litryn_stop_table *table,
                                            const litryn_quantity_length *dash, size_t count,
                                            size_t *handle);
/* The lengths a handle names, valid until the next intern into the table; false (and none) for
 * a handle the table, or a NULL one, does not have. */
bool litryn_stop_table_dash(const litryn_stop_table *table, size_t handle,
                            const litryn_quantity_length **dash, size_t *count);
/* The handle in `into` of the list `handle` names in `from`. */
litryn_result litryn_stop_table_translate_dash(litryn_stop_table *into,
                                               const litryn_stop_table *from, size_t handle,
                                               size_t *out);
/* Whether the lists `a` names in `ta` and `b` in `tb` are the same, compared by handle in one table
 * and length by length across two. */
bool litryn_stop_table_dash_equal(const litryn_stop_table *ta, size_t a,
                                  const litryn_stop_table *tb, size_t b);

/* The same for a gradient's `count` stops. */
litryn_result litryn_stop_table_intern_gradient(litryn_stop_table *table,
                                                const litryn_gradient_stop *stops, size_t count,
                                                size_t *handle);
bool litryn_stop_table_gradient(const litryn_stop_table *table, size_t handle,
                                const litryn_gradient_stop **stops, size_t *count);
litryn_result litryn_stop_table_translate_gradient(litryn_stop_table *into,
                                                   const litryn_stop_table *from, size_t handle,
                                                   size_t *out);
/* Whether gradient `a`, its stops in `ta`, and `b`, its in `tb`, paint alike: their form, angle
 * and stops, compared by handle in one table and stop by stop across two. */
bool litryn_stop_table_gradient_equal(const litryn_stop_table *ta, const litryn_gradient *a,
                                      const litryn_stop_table *tb, const litryn_gradient *b);

#endif
