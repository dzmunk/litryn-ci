#ifndef LITRYN_AUTHORED_EDIT_CONTEXT_H
#define LITRYN_AUTHORED_EDIT_CONTEXT_H

#include "authored_edit_private.h"
#include "syntax_internal.h"

/* Current-state queries borrow one unchanged source/syntax/result association.
 * Snapshot lifetime covers every use of returned coordinates and handles.
 * Unless explicitly documented below, outputs are caller-owned values, no
 * temporary allocation escapes, and failure needs no cleanup. Partial value
 * outputs on failure/refusal are not facts a caller may reuse. No publication. */
litryn_result litryn_edit_root_content(const litryn_authored_result *result,
                                       litryn_authored_handle *out_body,
                                       litryn_authored_origin *out_origin);

/* Tiny read/accounting primitive: keep header-spelling and syntax-record loops
 * local across planner translation units. Borrows the checked snapshot. */
static inline size_t litryn_edit_record_start(const litryn_syntax_tree *syntax, size_t entry)
{
    size_t prefix[LITRYN_BLOCK_METRICS];
    litryn_blocks_prefix(&syntax->records, entry, prefix);
    return prefix[0];
}

litryn_result litryn_edit_leaf_at(const litryn_syntax_tree *syntax, size_t position,
                                  size_t *out_entry, litryn_authored_edit_measurement *measurement);

/* Zero-initialize context. Always destroy it after acquisition, including errors
 * and capability refusals: either allocation can have succeeded. Bytes/fragments
 * are owned by context; handles and coordinates require the original snapshot. */
litryn_result litryn_edit_find_text_context(const litryn_authored_text_edit_request *request,
                                            litryn_allocator allocator,
                                            litryn_edit_text_context *context,
                                            litryn_authored_edit_measurement *measurement,
                                            litryn_authored_edit_capability *capability);

void litryn_edit_destroy_text_context(litryn_allocator allocator,
                                      litryn_edit_text_context *context);
/* Whether syntax CONTENT `entry` is a native scope's body (\\block, \\heading, \\item, a row's
 * cell...), whose text is authored directly in its paragraph's flow. */
bool litryn_edit_presentation_content(const litryn_authored_text_edit_request *request,
                                      size_t entry, litryn_authored_edit_measurement *work,
                                      size_t limit, bool *limited);

litryn_result litryn_edit_find_scoped_text_context(const litryn_authored_text_edit_request *request,
                                                   litryn_allocator allocator,
                                                   const litryn_authored_content_scope *scope,
                                                   litryn_edit_text_context *context,
                                                   litryn_authored_edit_measurement *measurement,
                                                   litryn_authored_edit_capability *capability);

bool litryn_edit_syntax_node_clean(const litryn_syntax_tree *syntax, size_t entry,
                                   litryn_authored_edit_measurement *measurement);

litryn_result litryn_edit_find_paragraph_context(const litryn_syntax_tree *syntax,
                                                 const litryn_authored_result *result,
                                                 litryn_authored_handle paragraph,
                                                 litryn_edit_paragraph_context *context,
                                                 litryn_authored_edit_measurement *measurement,
                                                 litryn_authored_edit_capability *capability);

litryn_result litryn_edit_paragraph_children(
    const litryn_authored_result *result, const litryn_edit_paragraph_context *paragraph,
    litryn_authored_handle selected_text, bool require_selected_text,
    litryn_authored_handle *out_first, litryn_authored_kind *out_first_kind,
    litryn_authored_handle *out_last, litryn_authored_kind *out_last_kind,
    size_t *out_selected_index, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability);

/* On capable success transfers one owned projection; caller destroys it exactly
 * once after all consumers (including Unicode validation) finish. Other paths
 * release partial ownership here. Block/context are values borrowing projection. */
litryn_result litryn_edit_project_edit_content(
    const litryn_authored_content_scope *scope, litryn_allocator allocator,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *result, litryn_source_id source_id, litryn_u64 expected_revision,
    size_t expected_length, litryn_authored_handle root, litryn_authored_handle selected_text,
    litryn_authored_profile_projection **out_projection, litryn_authored_profile_block *out_block,
    litryn_authored_profile_context *out_context, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability);

litryn_result litryn_edit_project_edit_root(
    litryn_allocator allocator, const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *result, litryn_source_id source_id, litryn_u64 expected_revision,
    size_t expected_length, litryn_authored_handle root, litryn_authored_handle selected_text,
    litryn_authored_profile_projection **out_projection, litryn_authored_profile_block *out_block,
    litryn_authored_profile_context *out_context, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability);

/* Rebind leaf facts in a validated owned projection; borrows it unchanged. */
litryn_result litryn_edit_formatted_projection_text(litryn_authored_formatted_text *,
                                                    litryn_authored_handle,
                                                    litryn_authored_edit_capability *,
                                                    litryn_authored_edit_measurement *);

litryn_result litryn_edit_whitespace_source_range(const litryn_source *source, litryn_u64 revision,
                                                  size_t start, size_t end, bool allow_initial_bom,
                                                  bool *out_whitespace, bool *out_newline,
                                                  litryn_authored_edit_measurement *measurement);

/* Tiny read/accounting primitive: keep header-spelling and syntax-record loops
 * local across planner translation units. Borrows the checked snapshot. */
static inline litryn_result litryn_edit_source_byte(const litryn_source *source,
                                                    litryn_u64 revision, size_t position,
                                                    unsigned char *out,
                                                    litryn_authored_edit_measurement *measurement)
{
    litryn_result status = litryn_source_copy(source, revision, position, 1, out);
    if (status == LITRYN_OK)
    {
        ++measurement->source_bytes_copied;
        ++measurement->context_bytes_inspected;
    }
    return status;
}

litryn_result litryn_edit_profile_root_syntax_entry(const litryn_syntax_tree *syntax,
                                                    const litryn_authored_profile_block *block,
                                                    const litryn_authored_profile_context *context,
                                                    litryn_authored_origin body_origin,
                                                    size_t *out_entry, size_t *out_owner,
                                                    litryn_authored_edit_measurement *measurement);

litryn_result litryn_edit_position_slot(const litryn_authored_text_edit_request *request,
                                        litryn_authored_paragraph_gap *gap, size_t position,
                                        litryn_authored_edit_measurement *measurement);

/* Validate a removable fixed header from its actual CST, retaining its byte extent.
 * Comment-bearing headers are preserved by refusing structural removal/duplication. */
litryn_result litryn_edit_fixed_header_end(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t entry,
                                           size_t *out_end, litryn_authored_edit_measurement *work,
                                           litryn_authored_edit_capability *capability);

/* Validate the actual scope; opening returns the canonical spelling for new
 * wrappers only. No allocation or source mutation. */
litryn_result litryn_edit_fixed_scope_header(const litryn_authored_paragraph_text_request *request,
                                             litryn_authored_profile_context scope,
                                             const unsigned char **opening, size_t *length,
                                             litryn_authored_edit_measurement *work,
                                             litryn_authored_edit_capability *capability);

litryn_result litryn_edit_expand_empty_scopes(const litryn_authored_paragraph_text_request *request,
                                              const litryn_authored_formatted_text *context,
                                              size_t *start, size_t *end,
                                              litryn_authored_edit_measurement *work,
                                              litryn_authored_edit_capability *capability);

litryn_result litryn_edit_deletion_body(const litryn_authored_paragraph_text_request *request,
                                        litryn_authored_handle *out_body,
                                        litryn_authored_origin *out_origin, size_t *out_start,
                                        size_t *out_end,
                                        litryn_authored_edit_capability *capability,
                                        litryn_authored_edit_measurement *measurement);

/* Acquires/releases its ordinary current projection within this call. Returned
 * domain and optional visible separator are values, with no owned temporary. */
litryn_result litryn_edit_query_delete_domain(litryn_allocator allocator,
                                              const litryn_authored_paragraph_text_request *request,
                                              litryn_authored_delete_domain *out_domain,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_authored_edit_measurement *out_measurement,
                                              litryn_edit_visible_separator *out_separator);

bool litryn_edit_deletion_has_comment(const litryn_authored_paragraph_text_request *request,
                                      const litryn_edit_paragraph_context *paragraph,
                                      litryn_authored_edit_measurement *work);

/* Prove one indexed root-Content neighbor is a supported Paragraph or blank marker.
 * Shared by vacancy and selected-break planning; no gap/newline admission implied. */
litryn_result litryn_edit_position_child(const litryn_authored_text_edit_request *request,
                                         litryn_authored_handle body, size_t index,
                                         litryn_authored_handle *child,
                                         litryn_authored_origin *origin, bool *marker,
                                         litryn_authored_edit_capability *capability,
                                         litryn_authored_edit_measurement *measurement);

litryn_result litryn_edit_clear_extent(const litryn_authored_paragraph_text_request *request,
                                       const litryn_authored_formatted_text *context, size_t *start,
                                       size_t *end, litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability);

litryn_result litryn_edit_content_owner(const litryn_authored_result *,
                                        const litryn_authored_content_scope *,
                                        litryn_authored_handle *, litryn_authored_origin *);
litryn_result litryn_edit_find_scoped_paragraph_context(
    const litryn_syntax_tree *, const litryn_authored_result *, litryn_authored_handle,
    const litryn_authored_content_scope *, litryn_edit_paragraph_context *,
    litryn_authored_edit_measurement *, litryn_authored_edit_capability *);
litryn_result litryn_edit_scoped_formatted_text_query(
    litryn_allocator, const litryn_authored_paragraph_text_request *,
    const litryn_authored_content_scope *, litryn_authored_formatted_text *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);
/* Internal same-Text selected break, acquired under one checked supplied Content. */
litryn_result litryn_edit_scoped_range_break_plan(
    litryn_allocator, const litryn_authored_paragraph_text_request *,
    const litryn_authored_content_scope *, litryn_authored_edit_line_ending,
    litryn_authored_text_edit_plan **, litryn_authored_edit_disposition *,
    litryn_authored_edit_capability *, litryn_authored_edit_measurement *);

litryn_result litryn_edit_request_body(const litryn_authored_text_edit_request *,
                                       litryn_authored_handle *, litryn_authored_origin *, size_t *,
                                       size_t *, litryn_authored_edit_capability *,
                                       litryn_authored_edit_measurement *);
#endif
