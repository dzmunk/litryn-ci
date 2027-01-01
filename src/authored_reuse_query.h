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

/* The body that holds the children of a Content or Paragraph node inside the document's own
 * Content; 0 for a node that holds them itself. */
litryn_result litryn_reuse_query_body(const litryn_authored_reuse_result *reuse,
                                      litryn_authored_handle node, litryn_u32 *out);
/* How many children a node has, wherever they are held. */
size_t litryn_reuse_query_child_count(const litryn_authored_reuse_result *reuse,
                                      const reuse_node *node);

/* Where an origin group stands: its item, that one's key in its body's sequence and absolute start,
 * and the source entry it is in. */
typedef struct reuse_group_place
{
    reuse_rope_item item;
    litryn_u64 key;
    size_t base;
    litryn_u32 entry;
} reuse_group_place;

litryn_result litryn_reuse_query_group_base(const litryn_authored_reuse_result *reuse,
                                            litryn_u32 group, reuse_group_place *out);

/* Where child `index` of the edited file's root Content stands among those of a book's view, and
 * for the number of them the place past the last. */
size_t litryn_reuse_query_view_place(const reuse_book *book, size_t index);

/* The bytes a node of any result stands over: from the first to the last of its whole origins, or
 * its first origin where it has none (a missing node's insertion point). */
litryn_result litryn_reuse_query_bytes(const litryn_authored_result *result,
                                       litryn_authored_handle node, size_t *out_start,
                                       size_t *out_end);

/* The bytes between a Content node's delimiters: its body origin. */
litryn_result litryn_reuse_query_between(const litryn_authored_result *result,
                                         litryn_authored_handle content,
                                         litryn_authored_range *out);

/* A node's name, REUSE_REF_NONE for none, of a page the result has a view of. */
reuse_ref litryn_reuse_query_name(const reuse_view *view, const reuse_node *node);

/* Those of `taken` (reuse_taken, by body and in order) that are body `body`'s: *count of them. */
const reuse_taken *litryn_reuse_query_taken(const litryn_vector *taken, litryn_u32 body,
                                            size_t *count);

/* A node's children but for those `taken`, and then its entries' targets, on a stack (reuse_ref),
 * the first on top. */
litryn_result litryn_reuse_query_push_inner(const litryn_authored_reuse_result *reuse,
                                            const reuse_view *view, const reuse_node *node,
                                            const litryn_vector *taken, litryn_vector *stack);

/* A subtree in document order (each node, what its children hold, then what its entries do) but for
 * the items `taken` of its bodies, its names and the bodies in it (litryn_u32), appended to
 * caller-owned operation vectors. On failure, vectors may contain a partial traversal; the caller
 * destroys them. The borrowed result must outlive traversal. Storage records/roots remain
 * immutable. */
litryn_result litryn_reuse_query_collect_subtree(const litryn_authored_reuse_result *reuse,
                                                 reuse_ref root, const litryn_vector *taken,
                                                 litryn_vector *nodes, litryn_vector *names,
                                                 litryn_vector *bodies);

/* reuse_rope_item.above of a child of `flags`. */
litryn_u32 litryn_reuse_query_above(const litryn_authored_result *result,
                                    litryn_authored_handle child, litryn_u32 flags);

#endif
