#ifndef LITRYN_LIST_LEVEL_H
#define LITRYN_LIST_LEVEL_H

#include "litryn/source.h"
#include "litryn/syntax.h"
#include "source_change.h"
#include <stdbool.h>

/* Items one level in or out in their lists (EDITING "Levels"). */

/* Why no item moves, the later one told where they stay for several reasons. */
typedef enum litryn_level_refusal
{
    LITRYN_LEVEL_DONE = 0,
    LITRYN_LEVEL_NO_ITEM,   /* No place stands in a list's item. */
    LITRYN_LEVEL_OUTERMOST, /* Out: its list stands in no item. */
    LITRYN_LEVEL_FIRST,     /* In: no item stands before it in its list. */
    LITRYN_LEVEL_DEEP,      /* In: a list in it would nest deeper than lists do. */
    LITRYN_LEVEL_PROBLEM    /* A list or an item there is not closed. */
} litryn_level_refusal;

/* The innermost items the `count` places stand in, ascending, one level in (`deeper`) or out, each
 * with all it holds, one that stands in another of them with that: the edits of `change`, empty and
 * not finished by it, the prose in a literal group they write in unopened. An item that cannot move
 * stays and is passed over, *refusal told where none can: one that cannot go in keeps those in it
 * where they are. Items after one another in a list go together: in, to the end of the list that
 * ends the item before them, or into a new one there of their list's kind; out, behind the item
 * their list is in, what follows them in it a list of the last one's own, so that the order of the
 * page stays. `compact` is the spacing of the options a new list is given. */
litryn_result litryn_list_level(litryn_allocator, const litryn_source *, litryn_u64 revision,
                                const litryn_syntax_tree *, const size_t *places, size_t count,
                                bool deeper, bool compact, litryn_source_change *change,
                                litryn_level_refusal *refusal);

#endif
