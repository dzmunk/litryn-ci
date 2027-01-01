#ifndef LITRYN_DELETED_SPACE_H
#define LITRYN_DELETED_SPACE_H
#include "litryn/types.h"
#include <stdbool.h>

/* Which space beside a deleted selection goes with it (EDITING "The space beside a deletion"): the
 * one that parted what was deleted from its neighbours and now parts nothing.
 * Pure: what stands beside the selection is read by the session (app/live_session_space.c). */

/* What stands directly beside the selection. */
typedef enum litryn_deleted_beside
{
    /* A word, or what stands for one: an object, a dash, code, which shows just what it holds. */
    LITRYN_DELETED_BESIDE_WORD,
    LITRYN_DELETED_BESIDE_SPACE,
    LITRYN_DELETED_BESIDE_LINE, /* A space the source writes as a line ending. */
    /* A paragraph's, a cell's or a note's edge, or what shows no space beside it: a `\\newline`, a
     * `\\tab`, a `\\space` of a fixed width. */
    LITRYN_DELETED_BESIDE_EDGE,
    LITRYN_DELETED_BESIDE_OPENING, /* An opening mark. */
    LITRYN_DELETED_BESIDE_CLOSING, /* A closing mark, or a note's. */
    /* A quotation mark: which of the two it is, what stands beyond it says. */
    LITRYN_DELETED_BESIDE_QUOTE,
    LITRYN_DELETED_BESIDE_COUNT
} litryn_deleted_beside;

typedef enum litryn_deleted_space
{
    LITRYN_DELETED_SPACE_BEFORE = -1,
    LITRYN_DELETED_SPACE_NONE = 0,
    LITRYN_DELETED_SPACE_AFTER = 1
} litryn_deleted_space;

/* The class of a character that is no space. */
litryn_deleted_beside litryn_deleted_beside_of(litryn_u32 scalar);

/* What a quotation mark before the selection, or `after` it, is with `beyond` on its other side. */
litryn_deleted_beside litryn_deleted_quote(litryn_deleted_beside beyond, bool after);

/* The space that goes, at most one. */
litryn_deleted_space litryn_deleted_space_of(litryn_deleted_beside before,
                                             litryn_deleted_beside after);
#endif
