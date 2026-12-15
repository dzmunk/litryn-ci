#ifndef LITRYN_NATIVE_GAP_H
#define LITRYN_NATIVE_GAP_H
#include "forward_targets.h"
#include "render_frame.h"

/* Operation-local geometry only. No source positions; no retained layout owner. */
typedef struct litryn_native_gap_placement
{
    size_t target, component, page, line, logical;
    litryn_i64 x, left, right, top, bottom;
    bool singleton_right;
} litryn_native_gap_placement;

typedef struct litryn_native_gap_placements
{
    litryn_vector placements;
    const litryn_render_frame *frame; /* Construction association only. */
    size_t visits, storage_bytes;
} litryn_native_gap_placements;

typedef struct litryn_native_gap_limits
{
    size_t gaps, records, storage_bytes, visits;
} litryn_native_gap_limits;

litryn_result litryn_native_gap_create(litryn_allocator, const litryn_render_frame *,
                                       const litryn_forward_targets *, litryn_native_gap_limits,
                                       litryn_native_gap_placements *);
void litryn_native_gap_destroy(litryn_native_gap_placements *);
#endif
