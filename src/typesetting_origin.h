#ifndef LITRYN_TYPESETTING_ORIGIN_H
#define LITRYN_TYPESETTING_ORIGIN_H

#include <litryn/types.h>

/* A result's scalars, graphemes, glyphs and clusters lie in rows (typesetting_rows.h), each a
 * paragraph's or a part's of a long one, whose records are numbered as their shaping numbered
 * them. A cluster and its glyphs are always in one row. */
enum
{
    LITRYN_TYPESETTING_SCALARS,
    LITRYN_TYPESETTING_GRAPHEMES,
    LITRYN_TYPESETTING_GLYPHS,
    LITRYN_TYPESETTING_CLUSTERS,
    LITRYN_TYPESETTING_KINDS
};

/* A paragraph's record identity, and the extents it took unchanged from either end of its
 * predecessor(s). These count the copied edges of rows too. Each count is of one kind above,
 * the last of the runs starting there. An id of zero proves nothing. */
typedef struct litryn_typesetting_extent
{
    litryn_u64 id;
    litryn_u32 rows; /* Of the records below, this many whole rows are shared. */
    litryn_u32 count[LITRYN_TYPESETTING_KINDS + 1];
} litryn_typesetting_extent;

typedef struct litryn_typesetting_origin
{
    litryn_u64 id;
    litryn_typesetting_extent head, tail;
} litryn_typesetting_origin;

#endif
