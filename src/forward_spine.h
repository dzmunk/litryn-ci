#ifndef LITRYN_FORWARD_SPINE_H
#define LITRYN_FORWARD_SPINE_H
#include "forward_targets.h"

/* A chunk's targets and mappings (litryn_forward_chunk), in one allocation after it. */
struct litryn_forward_chunk
{
    litryn_allocator allocator;
    size_t references, target_count, mapping_count, bytes;
    /* The highest handle any of its targets names, plus one: no node at a handle below the
     * least node count since it was made has moved. */
    size_t top;
    bool leans;   /* A mapping holds a target before the chunk's. */
    bool objects; /* An object's target, its origin relative to the chunk's source. */
    /* A note body's Text (scoped): another item's node, which an update may lower again while
     * this chunk's item is kept, giving it another token. */
    bool scoped;
    bool authored; /* A target names an authority. */
    litryn_forward_target *targets;
    litryn_i64 *mappings; /* Relative to the chunk's first target; INT64_MIN for none. */
};

#define LITRYN_FORWARD_NO_TARGET INT64_MIN

litryn_result litryn_forward_spine_create(litryn_allocator, size_t, litryn_forward_spine **);
void litryn_forward_spine_drop(litryn_forward_spine *);
void litryn_forward_chunk_hold(litryn_forward_chunk *);
#endif
