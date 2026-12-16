#ifndef LITRYN_CHANGE_H
#define LITRYN_CHANGE_H

#include "litryn/result.h"
#include "litryn/types.h"

/* Borrowed plain values describing ONE exact committed byte-changing source
 * transaction. Starts refer to the old revision, strictly increase, and deleted
 * ranges do not overlap. Inserted bytes are owned by the new source, not here.
 * The caller attests that this is the transaction actually applied to that same
 * source. Validation cannot prove history or cross-object source identity. */
typedef struct litryn_text_change
{
    size_t old_start;
    size_t old_length;
    size_t new_length;
} litryn_text_change;

typedef struct litryn_text_transition
{
    litryn_u64 old_revision;
    litryn_u64 new_revision;
    size_t old_length;
    size_t new_length;
    const litryn_text_change *changes;
    size_t count;
} litryn_text_transition;

litryn_result litryn_text_transition_validate(const litryn_text_transition *transition);
/* Map a wholly unchanged range. Zero-width positions touching any replacement
 * (including an insertion) are deliberately rejected: no anchor affinity is
 * inferred. Outputs are unchanged on failure. Nonempty ranges may abut edits. */
litryn_result litryn_text_transition_map_old(const litryn_text_transition *transition, size_t start,
                                             size_t length, size_t *out_start);
litryn_result litryn_text_transition_map_new(const litryn_text_transition *transition, size_t start,
                                             size_t length, size_t *out_start);

#endif
