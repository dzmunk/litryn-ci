#ifndef LITRYN_SYNTAX_SURROUNDINGS_H
#define LITRYN_SYNTAX_SURROUNDINGS_H

#include "litryn/syntax.h"
#include "litryn/vector.h"

/* A node round a body, or a name by which a decision tells which call, option or argument one of
 * those is: its record, its parent's place among them (LITRYN_SYNTAX_NONE for the source's), and
 * for a reader that links them the last child it met. */
typedef struct litryn_syntax_surrounding
{
    size_t entry, parent, last;
} litryn_syntax_surrounding;

/* Where the children of record `owner` stand, for `out` (litryn_syntax_surrounding): every node
 * that holds them, the source first and the owner last, each after its parent with the names of
 * those before it. A decision that reads where a node stands climbs from it to the calls round it
 * and reads their names, never what stands beside them, so it is the same for some of a body's
 * children as for the whole tree, and for two bodies whose surroundings read alike. */
litryn_result litryn_syntax_surroundings(const litryn_syntax_tree *tree, size_t owner,
                                         litryn_vector *out);

#endif
