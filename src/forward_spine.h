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

/* The caller holds the same chunk at both positions, with one authority. */
static inline litryn_result litryn_forward_run_append(litryn_vector *runs,
                                                      const litryn_forward_held *now,
                                                      const litryn_forward_held *was)
{
    if (runs->length)
    {
        litryn_forward_run *last = (litryn_forward_run *)runs->data + runs->length - 1;
        if (now->target == last->first + last->count &&
            was->target == last->previous + last->count &&
            now->logical - last->logical == was->logical - last->was_logical)
        {
            last->count += now->count;
            return LITRYN_OK;
        }
    }
    const litryn_forward_run run = {now->target, was->target, now->count, now->logical,
                                    was->logical};
    return litryn_vector_append(runs, &run, 1);
}

void litryn_forward_chunk_hold(litryn_forward_chunk *);
#endif
