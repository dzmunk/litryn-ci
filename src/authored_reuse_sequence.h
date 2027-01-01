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
 * it. Queries copy items/prefixes without acquiring pages or flattening owners. */
bool litryn_reuse_sequence_retain(reuse_rope *rope);
void litryn_reuse_sequence_release(reuse_rope *rope);
/* What a rope node takes of its domain's memory. */
size_t litryn_reuse_sequence_bytes(const reuse_rope *rope);
litryn_result litryn_reuse_sequence_build(reuse_domain *domain, const reuse_rope_item *items,
                                          size_t count, reuse_rope **out,
                                          litryn_authored_reuse_measurement *measurement);
/* Resolve an index to a borrowed leaf and its local slot, with the same
 * optional source prefix as sequence_get. */
litryn_result litryn_reuse_sequence_leaf(const reuse_rope *rope, size_t index,
                                         const reuse_rope **leaf, size_t *slot, size_t *prefix);
litryn_result litryn_reuse_sequence_get(const reuse_rope *rope, size_t index, reuse_rope_item *out,
                                        size_t *prefix);
/* How many items start, past their gaps, before `position`: a descent by width, not a walk. */
size_t litryn_reuse_sequence_count_before(const reuse_rope *rope, size_t position);
/* What items [first, end) give the node whose body they stand in, 0 for none: a descent to each
 * end, not a walk. */
litryn_u32 litryn_reuse_sequence_above(const reuse_rope *rope, size_t first, size_t end);
/* The first item from `first` on that is a \document (REUSE_ITEM_DOCUMENT); SIZE_MAX for none. */
size_t litryn_reuse_sequence_document(const reuse_rope *rope, size_t first);
/* A cursor at item `first` of a sequence, or past its last one. */
litryn_result litryn_reuse_sequence_cursor_init(const reuse_rope *rope, size_t first,
                                                reuse_rope_cursor *out);
litryn_result litryn_reuse_sequence_cursor_next(reuse_rope_cursor *cursor, reuse_rope_item *out);
bool litryn_reuse_sequence_local_summary_valid(const reuse_rope *rope);
/* The item of order key `key`, the width before its gap, and its place where `index` is given. */
litryn_result litryn_reuse_sequence_find_key(const reuse_rope *rope, litryn_u64 key,
                                             reuse_rope_item *out, size_t *prefix, size_t *index);
litryn_result litryn_reuse_sequence_replace(const reuse_rope *old, size_t start,
                                            size_t remove_count, const reuse_rope_item *insert,
                                            size_t insert_count, reuse_rope **out,
                                            litryn_authored_reuse_measurement *measurement);

#endif
