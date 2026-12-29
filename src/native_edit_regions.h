#ifndef LITRYN_NATIVE_EDIT_REGIONS_H
#define LITRYN_NATIVE_EDIT_REGIONS_H
#include "native_inspection.h"

/* One ordered reader per capture. The region at the front of a cluster may also be the next
 * cluster's starting point. */
typedef struct litryn_native_edit_regions
{
    litryn_inspection_reader reader;
    size_t count, index;
    litryn_inspection_binding first;
    bool have_first;
} litryn_native_edit_regions;

litryn_result litryn_native_edit_regions_after(litryn_native_edit_regions *, size_t page);
litryn_result litryn_native_edit_regions_seek(litryn_native_edit_regions *, size_t line,
                                              size_t cluster, size_t *visits, size_t limit);
#endif
