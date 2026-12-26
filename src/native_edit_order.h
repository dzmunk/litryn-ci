#ifndef LITRYN_NATIVE_EDIT_ORDER_H
#define LITRYN_NATIVE_EDIT_ORDER_H
#include "native_edit.h"

typedef bool (*litryn_edit_before_fn)(const void *context, const void *x, const void *y);
litryn_result litryn_edit_run_sort(litryn_allocator, void *, size_t, size_t, size_t,
                                   litryn_edit_before_fn, const void *);

bool litryn_edit_pair_in_order(const litryn_native_edit_cell *, const litryn_native_edit_cell *);
bool litryn_edit_pair_in_target(const litryn_native_edit_cell *, const litryn_native_edit_cell *);

/* Cells [first,end) within one segment are consecutive in both orders.
 * rank is their first position in logical order. */
typedef struct litryn_edit_slice
{
    size_t segment, first, end, rank;
} litryn_edit_slice;

litryn_result litryn_edit_slice_order(litryn_allocator, const litryn_native_edit_segment *,
                                      litryn_edit_slice *, size_t, bool *);
size_t litryn_edit_slice_cell(const litryn_edit_slice *, size_t, const litryn_native_edit_segment *,
                              size_t);
size_t litryn_edit_slice_target(const litryn_edit_slice *, size_t,
                                const litryn_native_edit_segment *, size_t, size_t);
#endif
