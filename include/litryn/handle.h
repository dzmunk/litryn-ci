#ifndef LITRYN_HANDLE_H
#define LITRYN_HANDLE_H

#include <stdbool.h>

#include "litryn/result.h"
#include "litryn/types.h"

/* Container-local identity, not a pointer, dense-array position, serialized
 * format, or globally unique ID. A future slot table maps index to dense storage.
 * Generation zero is reserved; index zero is usable. */
typedef struct litryn_handle
{
    litryn_u32 index;
    litryn_u32 generation;
} litryn_handle;

litryn_handle litryn_handle_null(void);
bool litryn_handle_is_well_formed(litryn_handle handle);
bool litryn_handle_equal(litryn_handle left, litryn_handle right);

/* 0 advances to the first live generation (1). UINT32_MAX returns LIMIT and
 * leaves *out_generation unchanged: retire that slot permanently, never wrap.
 * A handle is live ONLY when its owner verifies index bounds, slot occupancy,
 * and matching generation. This foundation does not implement that registry. */
litryn_result litryn_generation_next(litryn_u32 generation, litryn_u32 *out_generation);

#endif
