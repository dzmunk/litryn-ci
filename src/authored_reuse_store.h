#ifndef LITRYN_AUTHORED_REUSE_STORE_H
#define LITRYN_AUTHORED_REUSE_STORE_H

#include "authored_reuse_private.h"

/* Domain creation returns one owned reference. Pages and map roots carry
 * references within that domain; only results retain the domain itself. Keep the
 * domain alive until all temporary page/map ownership has been released. Release and
 * destroy consume ownership, including partially staged results.
 * Map/catalog builders borrow input arrays/pages and acquire output references.
 * On failure they clean partial roots; destroy is valid for zero-initialized maps.
 * replace_pv consumes the replacement root and releases the target's previous root.
 * result_allocate/clone return both owned outer result and its borrowed reuse
 * pointer; destroy only the outer result through litryn_authored_result_destroy.
 * The domain and all borrowed inputs must stay alive for each call.
 * Clone borrows an immutable result and returns an owned unpublished result; it
 * unwinds every acquired reference on failure. It does not copy owner contents.
 * Dense remapping, catalog and locator changes, and order-key assignment mutate
 * only an unpublished result owned by the coordinator. A failure may leave that
 * staging result partially changed: destroy it, never publish or retry it.
 * No function here publishes a committed result to an external caller. */
litryn_result litryn_reuse_store_domain_create(litryn_allocator allocator, reuse_domain **out);
void litryn_reuse_store_domain_release(reuse_domain *domain);
void litryn_reuse_store_page_release(reuse_page *page);
void litryn_reuse_store_pv_destroy(reuse_pv *vector);
litryn_result litryn_reuse_store_pv_build(reuse_domain *domain, const litryn_u64 *values,
                                          size_t count, reuse_pv_kind kind, reuse_pv *out);
litryn_result litryn_reuse_store_build_catalog(reuse_domain *domain, reuse_page *const *pages,
                                               size_t page_count, const reuse_ref *node_forward,
                                               size_t node_count, const reuse_ref *name_forward,
                                               size_t name_count, reuse_pv *out,
                                               litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_store_result_allocate(reuse_domain *domain,
                                                 litryn_authored_result **out_result,
                                                 litryn_authored_reuse_result **out_reuse);
litryn_result litryn_reuse_store_replace_pv(reuse_pv *target, reuse_pv replacement);
litryn_result litryn_reuse_store_catalog_add_page(litryn_authored_reuse_result *reuse,
                                                  reuse_page *page,
                                                  litryn_authored_reuse_measurement *measurement);
/* Name handles stay dense: the added names fill the removed names' handles, then the names
 * past the new count move into the holes left, then the rest append. */
litryn_result litryn_reuse_store_remap_names(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             litryn_authored_reuse_measurement *measurement);

/* A made node standing for a removed one, which takes its handle. */
typedef struct reuse_handle_pair
{
    reuse_ref made;
    litryn_u32 handle;
} reuse_handle_pair;

/* Node handles never move: each pair gives its made node the handle of the removed node it
 * stands for, every other removed node's handle becomes a hole that names no node again, and
 * every other added node takes a new handle past the last. Once holes pass half of the handles
 * and LITRYN_REUSE_COMPACT_FLOOR the store is compacted in the same edit (measurement->renumbered).
 */
litryn_result litryn_reuse_store_remap_nodes(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             const reuse_handle_pair *pairs, size_t pair_count,
                                             litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_store_locator_set(litryn_authored_reuse_result *reuse, litryn_u32 group,
                                             litryn_u64 key, litryn_u64 parent,
                                             litryn_authored_reuse_measurement *measurement);
/* Every origin group of a root item and of its body's items located at their keys (set), or
 * cleared. */
litryn_result litryn_reuse_store_item_locators(litryn_authored_reuse_result *reuse,
                                               const reuse_rope_item *item, bool set,
                                               litryn_authored_reuse_measurement *measurement);
/* Keys for items replacing `removal_count` at `insertion_index` of a body, between its neighbours';
 * LITRYN_ERROR_LIMIT when none is left there (the caller lowers in full). */
litryn_result litryn_reuse_store_assign_body_keys(const reuse_rope *body, size_t insertion_index,
                                                  size_t removal_count, reuse_rope_item *items,
                                                  size_t count);
litryn_result litryn_reuse_store_assign_order_keys(litryn_authored_reuse_result *reuse,
                                                   size_t insertion_index, size_t removal_count,
                                                   reuse_rope_item *items, size_t count,
                                                   litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_store_clone(const litryn_authored_result *old_result,
                                       litryn_authored_result **out_result,
                                       litryn_authored_reuse_result **out_reuse);

#endif
