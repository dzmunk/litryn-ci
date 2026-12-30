#ifndef LITRYN_AUTHORED_REUSE_STORE_H
#define LITRYN_AUTHORED_REUSE_STORE_H

#include "authored_reuse_private.h"

/* Domain creation returns one owned reference. Pages and map roots carry
 * references within that domain; only results retain the domain itself. Keep the
 * domain alive until all temporary page/map ownership has been released. Release and
 * destroy consume ownership, including partially staged results.
 * Map/catalog builders borrow input arrays/pages and acquire output references.
 * On failure they clean partial roots; destroy is valid for zero-initialized maps.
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
litryn_result litryn_reuse_store_catalog_add_page(litryn_authored_reuse_result *reuse,
                                                  reuse_page *page,
                                                  litryn_authored_reuse_measurement *measurement);

/* A made node, or its name, standing for a removed one, which takes its handle. */
typedef struct reuse_handle_pair
{
    reuse_ref made;
    litryn_u32 handle;
} reuse_handle_pair;

/* Name handles stay dense: each pair's made name takes the handle of the removed one it stands
 * for, the other added names fill the handles left, then the names past the new count move into
 * those that remain, or the rest append. */
litryn_result litryn_reuse_store_remap_names(litryn_authored_reuse_result *reuse,
                                             const reuse_ref *removed, size_t removed_count,
                                             const reuse_ref *added, size_t added_count,
                                             const reuse_handle_pair *pairs, size_t pair_count,
                                             litryn_authored_reuse_measurement *measurement);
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
/* One owned body over `items`, which it holds; NULL for a file's without any. */
litryn_result litryn_reuse_store_body_create(reuse_domain *domain, reuse_rope *items,
                                             reuse_ref content, litryn_u32 group, size_t start,
                                             reuse_body **out);
void litryn_reuse_store_body_release(reuse_body *body);
/* The other files of a book, `files` of them, with room for `runs` runs; the caller's to fill. */
litryn_result litryn_reuse_store_book_create(reuse_domain *domain, size_t files, size_t runs,
                                             reuse_book **out);
void litryn_reuse_store_book_release(reuse_book *book);
/* Body `id` as `body` states it, the result holding it, and its items' groups placed in it. */
litryn_result litryn_reuse_store_body_add(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                          reuse_body *body,
                                          litryn_authored_reuse_measurement *measurement);
/* Body `id` with these items and place, whose groups stay where they are. */
litryn_result litryn_reuse_store_body_set(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                          reuse_rope *items, reuse_ref content, litryn_u32 group,
                                          size_t start);
/* Body `id` gone and the places of its items, but for those another body holds by now; the bodies
 * inside it are not followed. */
litryn_result litryn_reuse_store_body_drop(litryn_authored_reuse_result *reuse, litryn_u32 id,
                                           litryn_authored_reuse_measurement *measurement);
/* `removed` items of a body at `index` replaced by `count`, each given an order key and its group
 * placed there; an item with the group of the one it replaces is that one made again. The item
 * after them then has the gap `next_gap` (NULL: the one it had). Where the keys beside leave no
 * room, the items around are given new ones too (measurement->placement_rebases). */
litryn_result litryn_reuse_store_splice(litryn_authored_reuse_result *reuse, litryn_u32 body,
                                        size_t index, size_t removed, reuse_rope_item *items,
                                        size_t count, const size_t *next_gap,
                                        litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_store_clone(const litryn_authored_result *old_result,
                                       litryn_authored_result **out_result,
                                       litryn_authored_reuse_result **out_reuse);

#endif
