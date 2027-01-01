#ifndef LITRYN_TAB_TABLE_H
#define LITRYN_TAB_TABLE_H

#include "litryn/vector.h"
#include "tab_align.h"

/* Shared tab stop lists (LANGUAGE §4): each distinct list once, named by a handle that stays while
 * its table lives, so records hold, copy and compare handles, not stops: two handles of one table
 * are equal exactly when their lists are. A table only grows. The lists the engine sets itself
 * have fixed handles below LITRYN_TAB_LIST_BUILT_IN, the same in every table and read without
 * one. A list has any number of stops, each leader any number of bytes. */
enum
{
    LITRYN_TAB_LIST_NONE,     /* No explicit stops: the default ones only. */
    LITRYN_TAB_LIST_LINE_END, /* Text ending at the line's end. */
    /* The same after dots, ". " repeated: a contents page number's. */
    LITRYN_TAB_LIST_LINE_END_DOTS,
    /* A displayed equation's: its maths centred on half the measure, its number ending at the
     * end. */
    LITRYN_TAB_LIST_EQUATION,
    LITRYN_TAB_LIST_BUILT_IN
};

typedef struct litryn_tab_table
{
    litryn_allocator allocator;
    litryn_vector lists; /* Its lists past the built-in ones: first stop, count and hash. */
    litryn_vector stops; /* litryn_tab_stop, each list's in order. */
    litryn_vector text;  /* Every leader's bytes. */
    size_t *slots;       /* Open addressing by hash: a list's index plus one, zero for empty. */
    size_t slot_count;   /* Zero or a power of two, kept at most half full. */
} litryn_tab_table;

litryn_result litryn_tab_table_init(litryn_tab_table *table, litryn_allocator allocator);
void litryn_tab_table_destroy(litryn_tab_table *table);
/* The handle of `list`'s stops (its size is not the list's): an equal list's, else a new one.
 * A failure leaves every handle as it was. */
litryn_result litryn_tab_table_intern(litryn_tab_table *table, const litryn_tab_stops *list,
                                      size_t *handle);
/* The stops a handle names, `size` as given; false (and no stops) for a handle the table, or a
 * NULL one, does not have. */
bool litryn_tab_table_stops(const litryn_tab_table *table, litryn_tab_held held,
                            litryn_tab_stops *out);
/* The handle in `into` of the list `handle` names in `from`. */
litryn_result litryn_tab_table_translate(litryn_tab_table *into, const litryn_tab_table *from,
                                         size_t handle, size_t *out);
/* Whether the lists `a` names in `ta` and `b` in `tb` are the same, compared by handle in one table
 * and stop by stop across two. */
bool litryn_tab_table_equal(const litryn_tab_table *ta, size_t a, const litryn_tab_table *tb,
                            size_t b);
/* The bytes it holds. */
size_t litryn_tab_table_bytes(const litryn_tab_table *table);

#endif
