#ifndef LITRYN_EDITOR_VIEW_STORE_H
#define LITRYN_EDITOR_VIEW_STORE_H

#include "editor_view_internal.h"
#include "editor_view_persistent.h"

litryn_result
litryn_editor_view_store_prepare(litryn_allocator allocator, const litryn_editor_view *donor,
                                 size_t fail_retain, litryn_editor_view_store **out_store,
                                 litryn_editor_view_preparation_measurement *out_measure);
void litryn_editor_view_store_destroy(litryn_editor_view_store *store);
size_t litryn_editor_view_store_block_count(const litryn_editor_view_store *store);
size_t litryn_editor_view_store_run_count(const litryn_editor_view_store *store);
litryn_result litryn_editor_view_store_block(const litryn_editor_view_store *store, size_t index,
                                             litryn_editor_view_block *out_block);
litryn_result litryn_editor_view_store_run(const litryn_editor_view_store *store, size_t index,
                                           litryn_editor_view_run *out_run);
/* Canonical bounded one/two-owner scratch; never a whole-body traversal. */
litryn_result litryn_editor_view_create_owner_region(litryn_allocator allocator,
                                                     const litryn_editor_view_request *request,
                                                     const litryn_authored_handle *owners,
                                                     size_t count, litryn_editor_view **out_view);
bool litryn_editor_view_owner_is_nonrendering(const litryn_authored_result *result,
                                              litryn_authored_handle owner,
                                              const litryn_authored_node_info *info,
                                              litryn_result *out_status);
#endif
