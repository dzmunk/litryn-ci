#ifndef LITRYN_AUTHORED_REUSE_IMPORT_H
#define LITRYN_AUTHORED_REUSE_IMPORT_H

#include "authored_reuse_private.h"

/* Import borrows canonical results for the call, copying records into owned
 * dense pages; no source/result pointer survives. init creates an empty owning
 * import, destroy releases all its pages/vectors including after failed import.
 * litryn_reuse_import_children returns a caller-owned mapping allocated with domain->allocator
 * on success (node_count * sizeof(reuse_ref)); free it after composition. The
 * import and mapping stay alive through map/shell staging. A failed import may
 * have appended pages: destroy it; do not reuse it. Shell constructors return one
 * owned page on success; callers release it after catalog acquisition or failure.
 * Keep the domain alive through import/page destruction. Shape/query inputs are
 * borrowed and outputs are copied values. children requires a donor that passed
 * the complete authored check earlier in the same unchanged operation; its own
 * structural/range checks remain in place. The coordinator owns that validation. */
typedef struct reuse_import
{
    litryn_vector pages; /* reuse_page * */
    litryn_vector nodes; /* reuse_ref */
    litryn_vector names; /* reuse_ref */
    litryn_vector items; /* reuse_rope_item; each holds one reference on its body */
    size_t tail_gap;
} reuse_import;

typedef struct reuse_root_shape
{
    litryn_authored_handle document;
    litryn_authored_handle content;
    litryn_authored_handle configuration;
} reuse_root_shape;

litryn_result litryn_reuse_import_init(reuse_import *import, litryn_allocator allocator);
void litryn_reuse_import_destroy(reuse_import *import);
litryn_result litryn_reuse_import_root_shape(const litryn_authored_result *source,
                                             reuse_root_shape *out);
litryn_result
litryn_reuse_import_create_header_page(reuse_domain *domain, size_t source_length,
                                       size_t root_child_count, bool descendants_have_issues,
                                       reuse_ref configuration, reuse_page **out_page,
                                       reuse_ref *out_content, reuse_ref *out_document,
                                       litryn_authored_reuse_measurement *measurement);

/* bodies: a construct child without a core form gets its Content argument's children as a
 * sequence (root children); false for children that become a body's items. */
litryn_result litryn_reuse_import_children(
    reuse_domain *domain, const litryn_authored_result *source, reuse_import *import,
    size_t region_start, size_t region_end, bool bodies, const reuse_root_shape *requested_shape,
    reuse_ref **out_source_mapping, litryn_authored_handle *out_document,
    litryn_authored_handle *out_content, litryn_authored_reuse_measurement *measurement);

/* The ref a handle of a copied node's target takes. */
typedef struct reuse_handle_ref
{
    litryn_u32 handle;
    reuse_ref ref;
} reuse_handle_ref;

/* Nodes of `source` (a result before `transition`) copied onto one new page as they are after it:
 * every origin moved by the changes before it (none may lie inside one), relative to `base` within
 * `extent`, in `group`; targets by `targets` (each handle at its slot of `page_id`); the node at
 * `body` is its story's body Content, its children the root item's body sequence
 * (REUSE_BODY_CHILDREN). Appends the page and its node and name refs to `import`. */
litryn_result litryn_reuse_import_rebuild(reuse_domain *domain,
                                          const litryn_authored_result *source,
                                          const litryn_authored_handle *handles, size_t count,
                                          const reuse_handle_ref *targets, size_t target_count,
                                          const litryn_text_transition *transition,
                                          litryn_u32 group, size_t base, size_t extent, size_t body,
                                          litryn_u32 page_id, reuse_import *import,
                                          litryn_authored_reuse_measurement *measurement);
litryn_result litryn_reuse_import_page_id(reuse_domain *domain, litryn_u32 *out);

#endif
