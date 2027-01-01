#ifndef LITRYN_CHUNK_KEY_INDEX_H
#define LITRYN_CHUNK_KEY_INDEX_H
#include "litryn/types.h"
#include "litryn/vector.h"
#include <stdbool.h>
#include <stddef.h>

/* The chunk driver's index: a persistent B+ tree of distinct (key, label) pairs, ordered by key,
 * then label. A node, once made, never changes: an edit makes new nodes along the paths its pairs
 * take and holds every other node of the tree it was made from, so each tree stays what it was
 * while anything holds it, and trees made from one another share their unchanged subtrees. */
#define LITRYN_KEY_FANOUT 32u
/* Deeper than any tree of 2^64 pairs: a node other than a root holds at least a quarter of
 * LITRYN_KEY_FANOUT. */
#define LITRYN_KEY_DEPTH 24u

typedef struct litryn_key_pair
{
    litryn_u64 key, label;
} litryn_key_pair;

/* A pair to take out of a tree, or to put in. */
typedef struct litryn_key_op
{
    litryn_key_pair pair;
    bool insert;
} litryn_key_op;

typedef struct litryn_key_node litryn_key_node;

/* The ops' order: by pair, the removal of a pair before its insertion. */
int litryn_key_op_order(const void *a, const void *b);

/* `tree` (NULL for none) with the ops applied (in litryn_key_op_order, each removal naming a pair
 * the tree holds, each insertion one it does not, once the ops before it are applied), made in
 * `allocator`, `scratch` holding what it needs while it works: in time logarithmic in the tree
 * per op. `tree` is left as it was, also on a failure, which makes nothing. */
litryn_result litryn_key_tree_apply(litryn_allocator allocator, litryn_allocator scratch,
                                    const litryn_key_node *tree, const litryn_key_op *ops,
                                    size_t count, const litryn_key_node **out);
void litryn_key_tree_hold(const litryn_key_node *tree);
void litryn_key_tree_drop(litryn_allocator allocator, const litryn_key_node *tree);
/* What the tree's nodes hold, those it shares included. */
size_t litryn_key_tree_bytes(const litryn_key_node *tree);
/* How many of the tree's pairs come before `at`, and in *last the last of them, left as it is where
 * there is none: in time logarithmic in the tree. */
size_t litryn_key_tree_before(const litryn_key_node *tree, litryn_key_pair at,
                              litryn_key_pair *last);
/* The oracle: every node's order, height, fill, least pairs, bytes and number of pairs recomputed
 * and compared. The pairs it holds in *count. */
litryn_result litryn_key_tree_check(const litryn_key_node *tree, size_t *count);

/* Reads a tree's pairs in order from the first at or after a pair. */
typedef struct litryn_key_cursor
{
    const litryn_key_node *path[LITRYN_KEY_DEPTH];
    unsigned at[LITRYN_KEY_DEPTH];
    size_t depth; /* 0: past the last pair. */
} litryn_key_cursor;

void litryn_key_cursor_seek(const litryn_key_node *tree, litryn_key_pair at, litryn_key_cursor *c);
/* The pair the cursor is at; NULL past the last. */
const litryn_key_pair *litryn_key_cursor_get(const litryn_key_cursor *c);
void litryn_key_cursor_next(litryn_key_cursor *c);
#endif
