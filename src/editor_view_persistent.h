#ifndef LITRYN_EDITOR_VIEW_PERSISTENT_H
#define LITRYN_EDITOR_VIEW_PERSISTENT_H

#include "authored_presentation.h"
#include "editor_view_query.h"

typedef enum litryn_editor_view_update_mode
{
    LITRYN_EDITOR_VIEW_LOCAL_REUSE,
    LITRYN_EDITOR_VIEW_NOT_APPLICABLE
} litryn_editor_view_update_mode;

typedef enum litryn_editor_view_update_reason
{
    LITRYN_EDITOR_VIEW_UPDATE_NONE,
    LITRYN_EDITOR_VIEW_UPDATE_NO_CERTIFICATE,
    LITRYN_EDITOR_VIEW_UPDATE_FLAT_VIEW,
    LITRYN_EDITOR_VIEW_UPDATE_ALLOCATOR,
    LITRYN_EDITOR_VIEW_UPDATE_PROFILE,
    LITRYN_EDITOR_VIEW_UPDATE_ORIGIN
} litryn_editor_view_update_reason;

typedef struct litryn_editor_view_update_measurement
{
    litryn_editor_view_update_mode mode;
    litryn_editor_view_update_reason reason;
    size_t owners_replaced, owners_rebuilt, blocks_rebuilt, runs_rebuilt;
    size_t operation_records_queried;
    size_t owners_shared, blocks_shared, runs_shared;
    size_t payload_pages_allocated, shared_page_descriptors, page_slices_created;
    size_t directory_leaves_created, directory_branches_created, directory_nodes_visited;
    size_t shared_subtrees_retained, shared_directory_nodes;
    size_t profile_projections_attempted, profile_contexts, profile_events, profile_fragments;
    size_t locator_translations, origins_relativized;
    size_t allocation_calls, allocated_bytes, retained_calls, live_excess;
} litryn_editor_view_update_measurement;

/* Successful bounded populated-Paragraph replacement, independent of work counters.
 * first_block is a visible-block index (never an authored owner ordinal).
 * Exterior blocks/runs are shared unchanged. Values contain no predecessor,
 * storage pointer or certificate; consumers must bind them to publications. */
typedef struct litryn_editor_view_replacement
{
    bool valid;
    size_t first_block, old_runs, new_runs;
    size_t old_blocks, new_blocks;
} litryn_editor_view_replacement;

litryn_editor_view_replacement
litryn_editor_view_replaced_paragraph(const litryn_editor_view *view);

/* LOCAL_REUSE constructs only the bounded one/two-owner region and path-copy
 * publication.
 * NOT_APPLICABLE publishes nothing; caller explicitly uses canonical creation.
 * Errors leave both outputs unchanged. Matching allocator descriptor is required
 * for domain sharing. Old/new exact results are borrowed by their own snapshots.
 * No certificate/predecessor/transition chain survives publication. */
litryn_result
litryn_editor_view_update_persistent(litryn_allocator allocator, const litryn_editor_view *old_view,
                                     const litryn_editor_view_request *current,
                                     const litryn_authored_presentation_certificate *certificate,
                                     litryn_editor_view **out_view,
                                     litryn_editor_view_update_measurement *out_measurement);
litryn_editor_view_update_measurement
litryn_editor_view_update_measure(const litryn_editor_view *view);

typedef enum litryn_editor_view_preparation_disposition
{
    LITRYN_EDITOR_VIEW_PREPARED = 0,
    LITRYN_EDITOR_VIEW_NOT_PREPARED
} litryn_editor_view_preparation_disposition;

typedef enum litryn_editor_view_preparation_reason
{
    LITRYN_EDITOR_VIEW_PREPARATION_NONE = 0,
    LITRYN_EDITOR_VIEW_PREPARATION_FLAT_AUTHORED,
    LITRYN_EDITOR_VIEW_PREPARATION_ALREADY_PREPARED,
    LITRYN_EDITOR_VIEW_PREPARATION_BODY_UNSUPPORTED,
    LITRYN_EDITOR_VIEW_PREPARATION_RECOVERY,
    LITRYN_EDITOR_VIEW_PREPARATION_ORIGIN_NOT_RELATIVE,
    LITRYN_EDITOR_VIEW_PREPARATION_CROSS_PARAGRAPH_FLOW
} litryn_editor_view_preparation_reason;

typedef struct litryn_editor_view_preparation_measurement
{
    litryn_editor_view_preparation_disposition disposition;
    litryn_editor_view_preparation_reason reason;
    size_t owners_enumerated, blocks_consumed, runs_consumed;
    size_t locator_translations, origins_relativized;
    size_t payload_pages, directory_leaves, directory_branches, directory_height;
    size_t payload_bytes, prefix_bytes, directory_bytes;
    size_t allocation_calls, allocated_bytes, live_bytes;
    size_t retain_calls;
} litryn_editor_view_preparation_measurement;

/* One-time SAME-REVISION storage conversion. No profile projection or source
 * edit. Source/CST are borrowed only for association validation during the call;
 * prepared view borrows the same exact result through destruction. Success with
 * NOT_PREPARED and every operational error leave out_view unchanged. Operational
 * errors also leave out_measurement unchanged. */
litryn_result litryn_editor_view_prepare_persistent(
    litryn_allocator allocator, const litryn_editor_view *full_view,
    const litryn_editor_view_request *current, litryn_editor_view **out_view,
    litryn_editor_view_preparation_measurement *out_measurement);

/* Private audits/probes, never persistent user identities or normal host ABI. */
litryn_result litryn_editor_view_persistent_check(const litryn_editor_view *view);
litryn_editor_view_preparation_measurement
litryn_editor_view_preparation_measure(const litryn_editor_view *view);

typedef struct litryn_editor_view_audit_cursor
{
    const litryn_editor_view *view;
    const void *pending[128];
    size_t depth, owner, run, block_prefix, run_prefix, source_prefix;
    const void *leaf;
} litryn_editor_view_audit_cursor;

litryn_result litryn_editor_view_audit_begin(const litryn_editor_view *view,
                                             litryn_editor_view_audit_cursor *out_cursor);
litryn_result litryn_editor_view_audit_next(litryn_editor_view_audit_cursor *cursor,
                                            bool *out_available,
                                            litryn_editor_view_block *out_block);

/* Use a separate cursor instance for run enumeration. */
litryn_result litryn_editor_view_audit_next_run(litryn_editor_view_audit_cursor *cursor,
                                                bool *out_available,
                                                litryn_editor_view_run *out_run);

/* Test-only slice objects are storage ranges, NOT alternative EditorViews or
 * cross-revision publication. They retain pages/root/domain independently. */
typedef struct litryn_editor_view_test_slice litryn_editor_view_test_slice;

typedef struct litryn_editor_view_slice_info
{
    size_t owners, blocks, runs, source_width, first_gap;
    size_t page_references, root_references;
} litryn_editor_view_slice_info;

litryn_result litryn_editor_view_test_slice_create(const litryn_editor_view *view,
                                                   size_t first_owner, size_t owner_count,
                                                   size_t first_gap,
                                                   litryn_editor_view_test_slice **out_slice);
litryn_result litryn_editor_view_test_slice_clone(const litryn_editor_view_test_slice *slice,
                                                  litryn_editor_view_test_slice **out_slice);
void litryn_editor_view_test_slice_destroy(litryn_editor_view_test_slice *slice);
litryn_result litryn_editor_view_test_slice_check(const litryn_editor_view_test_slice *slice,
                                                  litryn_editor_view_slice_info *out_info);
void litryn_editor_view_test_fail_retain(const litryn_editor_view *view, size_t ordinal);
/* Preparation sweep for page/child/root retains; slices exercise domain retains. */
litryn_result litryn_editor_view_test_prepare_retain(litryn_allocator allocator,
                                                     const litryn_editor_view *full_view,
                                                     const litryn_editor_view_request *current,
                                                     size_t ordinal, litryn_editor_view **out_view);

litryn_result litryn_editor_view_test_adjust_width(const litryn_editor_view *view, bool corrupt);
litryn_result litryn_editor_view_test_retain_limits(const litryn_editor_view *view);

typedef struct litryn_editor_view_sharing_audit
{
    size_t owners, height, page_descriptors;
    size_t shared_owners, shared_page_descriptors, shared_directory_nodes;
} litryn_editor_view_sharing_audit;

/* Exhaustive cold test audit: verifies selected shared ranges, locator
 * membership and retain ownership. Never called by publication or a host. */
litryn_result litryn_editor_view_test_sharing(const litryn_editor_view *old_view,
                                              const litryn_editor_view *new_view,
                                              litryn_editor_view_sharing_audit *out_audit);

#endif
