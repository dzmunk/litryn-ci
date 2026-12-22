#ifndef LITRYN_AUTHORED_REUSE_SEQUENCE_H
#define LITRYN_AUTHORED_REUSE_SEQUENCE_H

#include "authored_reuse_private.h"

/* All input roots/items are borrowed for the call. Build/replace return one
 * owned immutable root on success (NULL for empty); release it if a later phase
 * fails. Pass an empty output slot. Once arguments are admitted, failure leaves
 * that slot NULL and releases all partial paths; invalid arguments leave it alone.
 * Retain acquires one reference or changes nothing; release consumes one. Root
 * references do not retain the domain: the caller keeps it alive until every
 * owned root is released (owning results provide that lifetime).
 * Cursors and lookup leaf pointers borrow the root snapshot and must not outlive
 * it. Queries copy items/prefixes without acquiring pages or flattening owners.
 * to_array is used only by the existing explicit order-key rebase/test path. */
bool litryn_reuse_sequence_retain(reuse_rope *rope);
void litryn_reuse_sequence_release(reuse_rope *rope);
litryn_result litryn_reuse_sequence_build(reuse_domain *domain, const reuse_rope_item *items,
                                          size_t count, reuse_rope **out,
                                          litryn_authored_reuse_measurement *measurement);
/* Resolve an index to a borrowed leaf and its local slot, with the same
 * optional source prefix as sequence_get. */
litryn_result litryn_reuse_sequence_leaf(const reuse_rope *rope, size_t index,
                                         const reuse_rope **leaf, size_t *slot, size_t *prefix);
litryn_result litryn_reuse_sequence_get(const reuse_rope *rope, size_t index, reuse_rope_item *out,
                                        size_t *prefix);
/* How many items start (their gap's first byte, the width before them) at or before `position`,
 * or before it when `strict`: a descent by width, not a walk. */
size_t litryn_reuse_sequence_count_starting(const reuse_rope *rope, size_t position, bool strict);
litryn_result litryn_reuse_sequence_cursor_init(const reuse_rope *rope, reuse_rope_cursor *out);
litryn_result litryn_reuse_sequence_cursor_next(reuse_rope_cursor *cursor, reuse_rope_item *out);
bool litryn_reuse_sequence_local_summary_valid(const reuse_rope *rope);
litryn_result litryn_reuse_sequence_find_key(const reuse_rope *rope, litryn_u64 key,
                                             reuse_rope_item *out, size_t *prefix);
litryn_result litryn_reuse_sequence_replace(const reuse_rope *old, size_t start,
                                            size_t remove_count, const reuse_rope_item *insert,
                                            size_t insert_count, reuse_rope **out,
                                            litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_sequence_to_array(const reuse_rope *rope, reuse_rope_item *items,
                                             size_t *cursor);

#endif
