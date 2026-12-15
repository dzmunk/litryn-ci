#ifndef LITRYN_AUTHORED_REUSE_QUERY_H
#define LITRYN_AUTHORED_REUSE_QUERY_H

#include "authored_reuse_private.h"

/* Read-only adaptation of immutable storage. Inputs, returned view/node
 * pointers and locators borrow the owning result snapshot. The caller keeps that
 * snapshot alive for all pointer use; no references are acquired or transferred.
 * Queries never mutate maps, pages, associations or publication state. */
litryn_result litryn_reuse_query_lookup_node_ref(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref ref, reuse_view **out_view,
                                                 reuse_node **out_node);
litryn_result litryn_reuse_query_public_to_node_ref(const litryn_authored_reuse_result *reuse,
                                                    litryn_authored_handle handle,
                                                    reuse_ref *out_ref, reuse_view **out_view,
                                                    reuse_node **out_node);
litryn_result litryn_reuse_query_ref_to_public(const litryn_authored_reuse_result *reuse,
                                               reuse_ref ref, litryn_authored_handle *out);

/* An origin group's item (a root item, or an item of a root item's body), its placement key in
 * that item's sequence, and the absolute start of the item. */
litryn_result litryn_reuse_query_group_base(const litryn_authored_reuse_result *reuse,
                                            litryn_u32 group, litryn_u64 *out_key,
                                            reuse_rope_item *out_item, size_t *out_base);

/* Append removed subtree references to caller-owned operation vectors. On failure,
 * vectors may contain a partial traversal; the caller destroys both. The borrowed
 * result must outlive traversal. Storage records/roots remain immutable. */
litryn_result litryn_reuse_query_collect_subtree(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref root, litryn_vector *nodes,
                                                 litryn_vector *names);

#endif
