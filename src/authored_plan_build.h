#ifndef LITRYN_AUTHORED_PLAN_BUILD_H
#define LITRYN_AUTHORED_PLAN_BUILD_H

#include "authored_plan.h"

typedef struct litryn_authored_plan_edit
{
    size_t start, delete_length;
    const unsigned char *insert;
    size_t insert_length;
} litryn_authored_plan_edit;

typedef struct litryn_authored_plan_basis
{
    const litryn_source *source;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
} litryn_authored_plan_basis;

/* Borrowed construction facts inside the plan's single allocation. Only planners
 * may mutate these before returning the plan; consumers use authored_plan.h.
 * Result/syntax pointers are identity tokens, never retained owning references.
 * No field exposes the plan's payload, source edits, or allocation layout. */
typedef struct litryn_authored_plan_draft
{
    litryn_authored_edit_post_selection post_selection;
    litryn_authored_edit_measurement measurement;
    const litryn_authored_result *literal_insert_result; /* Comparison tokens only. */
    const litryn_authored_result *paragraph_break_result;
    litryn_authored_handle paragraph_break_owner;
    const litryn_authored_result *deletion_result;
    litryn_authored_handle deletion_owner;
    const litryn_authored_result *wrapper_result;
    litryn_authored_wrapper_proof wrapper;
    const litryn_authored_result *replacement_result;
    litryn_authored_replacement_proof replacement;
    const litryn_authored_result *region_result;
    litryn_authored_paragraph_region region;
} litryn_authored_plan_draft;

/* Roles are part of the post-selection before validation. Owning planners prove
 * structural order/association; the finalizer checks coordinates and role/affinity
 * values and copies them into the owned plan. Text-only callers pass TEXT twice. */
litryn_result litryn_authored_plan_batch(
    litryn_allocator allocator, litryn_authored_plan_basis basis,
    const litryn_authored_plan_edit *edits, size_t edit_count, size_t footprint_start,
    size_t footprint_end, size_t post_start, size_t post_length,
    litryn_authored_edit_affinity post_start_affinity,
    litryn_authored_edit_affinity post_end_affinity, litryn_authored_selection_role post_start_role,
    litryn_authored_selection_role post_end_role, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_authored_plan_single(
    litryn_allocator allocator, litryn_authored_plan_basis basis, size_t edit_start,
    size_t edit_end, const unsigned char *insert, size_t insert_length, size_t caret_prefix,
    litryn_authored_edit_affinity caret_affinity, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement);

litryn_result litryn_authored_plan_map_retained(const litryn_authored_text_edit_plan *plan,
                                                size_t old_position, size_t *out_position);

/* Requires a nonnull, unpublished plan. The borrowed pointer expires with it. */
litryn_authored_plan_draft *litryn_authored_plan_draft_get(litryn_authored_text_edit_plan *plan);

/* Requires a prepared nonempty batch; used to copy its finalized change into
 * operation evidence without exposing mutable edit storage. */
litryn_text_change litryn_authored_plan_first_change(const litryn_authored_text_edit_plan *plan);

#endif
