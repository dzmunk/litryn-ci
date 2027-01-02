#ifndef LITRYN_AUTHORED_REUSE_CHANGES_H
#define LITRYN_AUTHORED_REUSE_CHANGES_H

#include "authored_reuse_private.h"
#include "edit_map.h"

/* What a splice asks of each node it made that takes a removed one's handle: whether it says what
 * that one said. Both results and the changes are borrowed. */
typedef struct reuse_saying
{
    const litryn_authored_reuse_result *in[2]; /* The last result, and the one staged from it with
                                                * everything made stored. */
    litryn_edit_index changes;                 /* The edit, in source bytes. */
    /* The origin groups last asked for, and where their items start. */
    litryn_u32 group[2];
    size_t base[2];
} reuse_saying;

/* *same: the made node differs from the removed one, of its kind and with as many children and
 * entries, only in what it holds and where it stands. Every change that meets it then lies in one
 * of those, which take in no byte more or less for it, and what a node says else it reads from its
 * own bytes. A Content node says nothing but what it holds, nor does a paragraph whose children
 * stand in a body. One with an issue of its own is never the same. */
litryn_result litryn_reuse_changes_same(reuse_saying *s, reuse_ref removed, reuse_ref made,
                                        bool *same);
/* *side: whether the made node begins where the edit left the beginning of the removed one, zero,
 * or may have, on either side of what it inserted there; before that, less than zero, or behind it,
 * as behind any beginning the edit took away. */
litryn_result litryn_reuse_changes_side(reuse_saying *s, reuse_ref removed, reuse_ref made,
                                        int *side);

#endif
