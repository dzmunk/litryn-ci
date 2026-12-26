#ifndef LITRYN_SNAPSHOT_UNITS_H
#define LITRYN_SNAPSHOT_UNITS_H
#include "evaluated_html.h"
#include "snapshot_chunks.h"

struct litryn_snapshot_written
{
    litryn_allocator allocator;
    size_t references;
    bool failed; /* While being made: something could not be kept, so nothing will be. */
    litryn_vector target_firsts;     /* Target index at each unit boundary. */
    litryn_vector bindings, targets; /* Unit pointers in order, NULL for an unshareable unit. */
};

/* A story's snapshot write: what its last write left, and what this one leaves (NULL: nothing),
 * the units it makes listed in made. */
typedef struct story_write
{
    const litryn_snapshot_written *last;
    const litryn_vector *target_runs;
    litryn_snapshot_written *next;
    litryn_vector *made;
    litryn_vector values; /* Scratch: a targets unit's values. */
} story_write;

litryn_result litryn_snapshot_written_create(litryn_allocator, litryn_snapshot_written **);
litryn_section_unit *litryn_snapshot_written_find(const litryn_vector *, size_t k, size_t count,
                                                  const void *values, size_t size);

litryn_result litryn_snapshot_values_init(litryn_allocator, story_write *);

/* Match targets [i, next) against the last write. A hit advances
 * *base to the last target's end. Otherwise values contains the new key
 * if *can_keep. The writer emits the complete unit on a miss. */
litryn_section_unit *litryn_snapshot_match_targets(story_write *s,
                                                   litryn_snapshot_target_cursor *cursor,
                                                   const litryn_forward_targets *edits, size_t i,
                                                   size_t next, size_t *base, bool *can_keep,
                                                   litryn_stage_count *work);
#endif
