#ifndef LITRYN_NATIVE_PACKET_BINDINGS_H
#define LITRYN_NATIVE_PACKET_BINDINGS_H

#include "native_edit.h"

enum
{
    BASE_CLUSTER,
    BASE_TARGET,
    BASE_GROUP,
    BASE_COMPONENT,
    BASE_LOGICAL,
    BASES
};

static inline void lowest(litryn_u64 *base, litryn_u64 value)
{
    *base = value < *base ? value : *base;
}

/* Segments on one retained page. A reading-order run may cut either
 * sequence at a line boundary. Offsets count within the current segment. */
typedef struct litryn_packet_binding_cursor
{
    const litryn_native_inspection *inspection;
    const litryn_native_edit *edit;
    size_t region_segment, regions_left, region;
    size_t cell_segment, cells_left, cell;
} litryn_packet_binding_cursor;

/* Take all remaining records before line stop. A missing base stays UINT64_MAX. */
litryn_result litryn_packet_binding_read(litryn_packet_binding_cursor *, size_t stop,
                                         litryn_u64 bases[BASES]);

#endif
