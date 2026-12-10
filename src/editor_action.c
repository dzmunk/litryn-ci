#include "editor_action.h"
#include "editor_range.h"
#include "editor_view_internal.h"

#include <string.h>

static litryn_result publish_unsupported(litryn_editor_action_capability capability,
                                         litryn_authored_edit_capability edit_capability,
                                         litryn_editor_action_resolution resolution,
                                         litryn_editor_action_measurement measurement,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_editor_action_capability *out_capability,
                                         litryn_authored_edit_capability *out_edit_capability,
                                         litryn_editor_action_resolution *out_resolution,
                                         litryn_editor_action_measurement *out_measurement)
{
    *out_plan = NULL;
    *out_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    *out_capability = capability;
    *out_edit_capability = edit_capability;
    *out_resolution = resolution;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

static litryn_result resolve_target(const litryn_editor_action_request *request,
                                    litryn_editor_view_block *out_block,
                                    litryn_editor_view_run *out_run,
                                    litryn_editor_action_resolution *out_resolution,
                                    litryn_editor_action_measurement *measurement,
                                    litryn_editor_action_capability *out_capability)
{
    litryn_editor_view_block block;
    litryn_editor_view_run run = {0};
    litryn_authored_edit_caret caret = {0};
    if (request->target.kind == LITRYN_EDITOR_VISUAL_RUN)
    {
        litryn_result status =
            litryn_editor_view_run_at(request->view, request->target.index, &run);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++measurement->run_records_queried;
        status = litryn_editor_view_block_at(request->view, run.block, &block);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++measurement->block_records_queried;
        litryn_editor_caret_query_disposition disposition;
        litryn_editor_caret_reason reason;
        litryn_editor_caret_candidate candidate;
        status = litryn_editor_caret_query_display(
            request->view, request->target.index, request->source, request->source_id,
            request->expected_revision, request->expected_length,
            request->target.display_byte_offset, &disposition, &reason, &candidate,
            &measurement->caret_query);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (disposition == LITRYN_EDITOR_CARET_QUERY_NONINTERACTIVE)
        {
            *out_capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET;
            return LITRYN_OK;
        }
        if (disposition == LITRYN_EDITOR_CARET_QUERY_NO_EXACT_BOUNDARY)
        {
            *out_capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_NO_EXACT_CARET;
            return LITRYN_OK;
        }
        caret = candidate.source;
    }
    else
    {
        litryn_result status =
            litryn_editor_view_block_at(request->view, request->target.index, &block);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++measurement->block_records_queried;
        litryn_editor_caret_disposition disposition;
        litryn_editor_caret_reason reason;
        status = litryn_editor_caret_empty_block(
            request->view, request->target.index, request->source, request->source_id,
            request->expected_revision, request->expected_length, &disposition, &reason, &caret);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (disposition != LITRYN_EDITOR_CARET_INTERACTIVE)
        {
            *out_capability = block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED
                                  ? LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK
                                  : LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET;
            return LITRYN_OK;
        }
    }
    *out_block = block;
    *out_run = run;
    *out_resolution = (litryn_editor_action_resolution){
        .has_source_caret = true,
        .source_caret = caret,
        .block =
            request->target.kind == LITRYN_EDITOR_VISUAL_RUN ? run.block : request->target.index,
    };
    *out_capability = LITRYN_EDITOR_ACTION_CAPABLE;
    return LITRYN_OK;
}

litryn_result litryn_editor_paragraph_correction_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_correction_direction direction,
    const litryn_authored_correction_text *retained_text, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_editor_action_measurement *out_measurement)
{
    if (out_plan == NULL || out_disposition == NULL || out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_correction_side sides[2] = {0};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_action_measurement work = {0};
    litryn_result status = litryn_authored_paragraph_correction_stage(
        allocator, request, direction, retained_text, sides, &plan, &disposition, &capability,
        &work.authored_edit);
    for (size_t i = 0; status == LITRYN_OK && plan != NULL && i < 2; ++i)
    {
        if (!litryn_authored_handle_is_valid(sides[i].text))
        {
            continue;
        }
        const litryn_authored_delete_domain domain = sides[i].domain;
        const size_t position = i == 0 ? domain.end - domain.suppressed_suffix
                                       : domain.start + domain.suppressed_prefix;
        litryn_editor_delete_selection boundary;
        status = litryn_editor_delete_discover(request->source, request->expected_revision,
                                               request->result, sides[i].text, domain, position,
                                               i != 0, &boundary, &work.correction_boundaries[i]);
        if (status == LITRYN_OK && boundary.outcome != LITRYN_EDITOR_DELETE_EDGE)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            plan = NULL;
            disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
        }
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

static litryn_result correct_text_edge(
    litryn_allocator allocator, const litryn_editor_action_request *request, size_t block_index,
    litryn_authored_handle paragraph, litryn_authored_handle text, size_t position, bool backward,
    bool *out_attempted, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_edit,
    litryn_editor_action_measurement *measurement)
{
    *out_attempted = false;
    if (backward ? block_index == 0
                 : block_index + 1 >= litryn_editor_view_block_count(request->view))
    {
        return LITRYN_OK;
    }
    litryn_result status;
    /* The genuine outward discovery above precedes candidate lookup.
     * The shared source stage proves immediate canonical adjacency and
     * retains the initiating Text, never selected-marker preferences. */
    litryn_editor_view_block neighbor;
    status = litryn_editor_view_block_at(request->view,
                                         backward ? block_index - 1 : block_index + 1, &neighbor);
    ++measurement->block_records_queried;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (neighbor.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE && neighbor.has_empty_insertion)
    {
        *out_attempted = true;
        const litryn_authored_text_edit_request correction_request = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE,
            .target = neighbor.owner,
            .selection = {neighbor.empty_insertion.start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
            .line_ending = request->line_ending};
        const litryn_authored_correction_text retained = {paragraph, text, position};
        litryn_editor_action_measurement correction = {0};
        status = litryn_editor_paragraph_correction_plan_create(
            allocator, &correction_request,
            backward ? LITRYN_AUTHORED_CORRECTION_BACKWARD : LITRYN_AUTHORED_CORRECTION_FORWARD,
            &retained, out_plan, out_disposition, out_capability, &correction);
        if (status == LITRYN_OK)
        {
            *out_edit = correction.authored_edit;
            memcpy(measurement->correction_boundaries, correction.correction_boundaries,
                   sizeof(measurement->correction_boundaries));
        }
        return status;
    }
    if (neighbor.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
    {
        *out_attempted = true;
        const litryn_authored_paragraph_join_request join = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .left = backward ? neighbor.owner : paragraph,
            .right = backward ? paragraph : neighbor.owner,
            .separator = LITRYN_AUTHORED_EDIT_JOIN_NONE};
        litryn_authored_formatted_text sides[2] = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_authored_edit_measurement work;
        status = litryn_authored_paragraph_join_stage(allocator, &join, sides, &plan, &disposition,
                                                      &capability, &work);
        if (status == LITRYN_OK && plan != NULL)
        {
            bool valid;
            status = litryn_editor_boundary_validate_join(
                request->source, request->expected_revision, sides[0].projection,
                sides[0].visible_start, sides[0].visible_end, sides[1].projection,
                sides[1].visible_start, sides[1].visible_end, &valid, &measurement->join_boundary);
            if (status == LITRYN_OK && !valid)
            {
                litryn_authored_text_edit_plan_destroy(plan);
                plan = NULL;
                disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
            }
        }
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_authored_profile_projection_destroy(sides[i].projection);
        }
        if (status != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            return status;
        }
        *out_plan = plan;
        *out_disposition = disposition;
        *out_capability = capability;
        *out_edit = work;
    }
    return LITRYN_OK;
}

/* Only genuine outward Unicode EDGE reaches this policy. An attempted
 * correction remains authoritative even when it refuses and returns no plan. */
static litryn_result resolve_text_edge(litryn_allocator allocator,
                                       const litryn_editor_action_request *request,
                                       const litryn_authored_paragraph_text_request *edit,
                                       size_t block, bool backward, bool outer, bool *out_handled,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_edit,
                                       litryn_editor_action_measurement *measurement)
{
    litryn_result status = correct_text_edge(
        allocator, request, block, edit->paragraph, edit->text, edit->selection.start, backward,
        out_handled, out_plan, out_disposition, out_capability, out_edit, measurement);
    if (status == LITRYN_OK && !*out_handled && outer)
    {
        *out_handled = true;
        status = litryn_authored_delete_plan_create(
            allocator, edit, LITRYN_AUTHORED_DELETE_GRAPHEME, true, false, out_plan,
            out_disposition, out_capability, out_edit);
    }
    return status;
}

/* New fixed-format leaf operations borrow one canonical Paragraph projection.
 * Mapping and operation permission stay separate; no source edit precedes both
 * original Unicode endpoint and survivor-seam validation. */
static litryn_result formatted_delete(litryn_allocator allocator,
                                      const litryn_authored_paragraph_text_request *request,
                                      bool range, bool backward, bool *out_edge,
                                      litryn_authored_text_edit_plan **out_plan,
                                      litryn_authored_edit_disposition *out_disposition,
                                      litryn_authored_edit_capability *out_capability,
                                      litryn_authored_edit_measurement *out_ownership,
                                      litryn_authored_edit_measurement *out_edit,
                                      litryn_editor_delete_measurement *out_unicode)
{
    litryn_authored_formatted_text context = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement ownership = {0};
    litryn_authored_edit_measurement edit_work = {0};
    litryn_editor_delete_measurement unicode = {.state_bytes = litryn_editor_delete_state_bytes()};
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_result status =
        litryn_authored_formatted_text_query(allocator, request, &context, &capability, &ownership);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const litryn_authored_delete_domain domain = {
        .start = context.paragraph.start,
        .end = context.paragraph.start + context.paragraph.length,
        .suppressed_prefix = context.visible_start - context.paragraph.start,
        .suppressed_suffix =
            context.paragraph.start + context.paragraph.length - context.visible_end,
        .projection = context.projection};
    litryn_editor_delete_selection selected;
    if (range)
    {
        status = litryn_editor_delete_validate_range(
            request->source, request->expected_revision, request->result, request->text, domain,
            request->selection.start, request->selection.start + request->selection.length,
            &selected, &unicode.original);
    }
    else
    {
        status = litryn_editor_delete_discover(
            request->source, request->expected_revision, request->result, request->text, domain,
            request->selection.start, backward, &selected, &unicode.original);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!range && selected.outcome == LITRYN_EDITOR_DELETE_EDGE &&
        request->selection.start == (backward ? context.visible_start : context.visible_end))
    {
        *out_edge = true;
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    litryn_authored_handle deletion_text = request->text;
    if (!range && selected.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
        (selected.start < context.leaf_start || selected.end > context.leaf_end))
    {
        litryn_authored_edit_measurement owner_work = {0};
        status = litryn_authored_formatted_deletion_owner(&context, selected.start, selected.end,
                                                          &context, &deletion_text, &capability,
                                                          &owner_work);
        ownership.profile_events_inspected += owner_work.profile_events_inspected;
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    if (selected.outcome != LITRYN_EDITOR_DELETE_SELECTED || selected.start < context.leaf_start ||
        selected.end > context.leaf_end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    if (selected.start != context.visible_start || selected.end != context.visible_end)
    {
        status = litryn_editor_delete_survivors(request->source, request->expected_revision,
                                                request->result, request->text, domain, selected,
                                                &selected, &unicode.surviving);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (selected.outcome != LITRYN_EDITOR_DELETE_SELECTED)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    litryn_authored_paragraph_text_request edit = *request;
    edit.text = deletion_text;
    edit.selection = (litryn_authored_edit_selection){selected.start, selected.end - selected.start,
                                                      LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                      LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    status = litryn_authored_formatted_delete_stage(allocator, &edit,
                                                    selected.start > context.leaf_start, &plan,
                                                    &disposition, &capability, &edit_work);
done:
    litryn_authored_profile_projection_destroy(context.projection);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    *out_ownership = ownership;
    *out_edit = edit_work;
    *out_unicode = unicode;
    return LITRYN_OK;
}

/* Existing sole-Text paths keep their independent proofs and work bounds. */
static litryn_result sole_text_owner(const litryn_authored_result *result,
                                     litryn_authored_handle paragraph, litryn_authored_handle text,
                                     bool *out)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, paragraph, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out = false;
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count == 1)
    {
        litryn_authored_handle child;
        status = litryn_authored_result_child(result, paragraph, 0, &child);
        if (status == LITRYN_OK)
        {
            *out = litryn_authored_handle_equal(child, text);
        }
    }
    return status;
}

litryn_result litryn_editor_action_plan_create(litryn_allocator allocator,
                                               const litryn_editor_action_request *request,
                                               litryn_authored_text_edit_plan **out_plan,
                                               litryn_authored_edit_disposition *out_disposition,
                                               litryn_editor_action_capability *out_capability,
                                               litryn_authored_edit_capability *out_edit_capability,
                                               litryn_editor_action_resolution *out_resolution,
                                               litryn_editor_action_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL || out_edit_capability == NULL ||
        out_resolution == NULL || request->source == NULL || request->syntax == NULL ||
        request->result == NULL || request->view == NULL ||
        request->kind < LITRYN_EDITOR_ACTION_INSERT_LITERAL ||
        request->kind > LITRYN_EDITOR_ACTION_LINE_BREAK ||
        request->target.kind < LITRYN_EDITOR_VISUAL_RUN ||
        request->target.kind > LITRYN_EDITOR_VISUAL_PARAGRAPH_START ||
        (request->target.kind != LITRYN_EDITOR_VISUAL_RUN &&
         request->target.display_byte_offset != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_edit_validate_state(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status =
        litryn_editor_view_validate_source(request->view, request->source, request->source_id,
                                           request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_editor_view_validate_result(request->view, request->result);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* Editing binds the actual source object, unlike read-only projection
     * comparisons using an equivalent source entry. Range actions already
     * enforce this identity through the endpoint resolver. */
    if (request->view->source_identity != request->source)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    litryn_editor_action_measurement measurement = {0};
    litryn_editor_action_resolution resolution = {0};
    litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
    if (request->kind == LITRYN_EDITOR_ACTION_LINE_BREAK &&
        request->target.kind != LITRYN_EDITOR_VISUAL_RUN)
    {
        return publish_unsupported(LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK,
                                   LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET, resolution, measurement,
                                   out_plan, out_disposition, out_capability, out_edit_capability,
                                   out_resolution, out_measurement);
    }
    if (request->target.kind == LITRYN_EDITOR_VISUAL_PARAGRAPH_START)
    {
        litryn_authored_text_edit_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .target_kind = LITRYN_AUTHORED_EDIT_PARAGRAPH_START,
            .selection = {request->target.index, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
            .line_ending = request->kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK
                               ? request->as.paragraph_break
                               : request->line_ending};
        litryn_authored_edit_capability edit_capability;
        if (request->kind == LITRYN_EDITOR_ACTION_INSERT_LITERAL)
        {
            edit.replacement = request->as.insert_literal.bytes;
            edit.replacement_length = request->as.insert_literal.length;
        }
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        if (request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ||
            request->kind == LITRYN_EDITOR_ACTION_DELETE_FORWARD)
        {
            status = litryn_editor_paragraph_correction_plan_create(
                allocator, &edit,
                request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                    ? LITRYN_AUTHORED_CORRECTION_BACKWARD
                    : LITRYN_AUTHORED_CORRECTION_FORWARD,
                NULL, &plan, &disposition, &edit_capability, &measurement);
        }
        else
        {
            status = litryn_authored_paragraph_position_plan_create(
                allocator, &edit, request->kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK, &plan,
                &disposition, &edit_capability, &measurement.authored_edit);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (plan != NULL)
        {
            resolution.has_source_caret = true;
            resolution.source_caret = (litryn_authored_edit_caret){
                request->source_id, request->expected_revision, request->target.index,
                LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        }
        *out_plan = plan;
        *out_disposition = disposition;
        *out_edit_capability = edit_capability;
        *out_capability = edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE
                              ? LITRYN_EDITOR_ACTION_CAPABLE
                              : LITRYN_EDITOR_ACTION_UNSUPPORTED_UNDERLYING_EDIT;
        *out_resolution = resolution;
        if (out_measurement != NULL)
        {
            *out_measurement = measurement;
        }
        return LITRYN_OK;
    }
    litryn_editor_view_block block;
    litryn_editor_view_run run;
    status = resolve_target(request, &block, &run, &resolution, &measurement, &capability);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_EDITOR_ACTION_CAPABLE)
    {
        return publish_unsupported(capability, LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET, resolution,
                                   measurement, out_plan, out_disposition, out_capability,
                                   out_edit_capability, out_resolution, out_measurement);
    }
    if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_UNSUPPORTED)
    {
        return publish_unsupported(LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK,
                                   LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET, resolution, measurement,
                                   out_plan, out_disposition, out_capability, out_edit_capability,
                                   out_resolution, out_measurement);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement edit_measurement = {0};
    const litryn_authored_edit_selection selection = {
        .start = resolution.source_caret.position,
        .length = 0,
        .start_affinity = resolution.source_caret.affinity,
        .end_affinity = resolution.source_caret.affinity,
    };
    if (request->kind == LITRYN_EDITOR_ACTION_LINE_BREAK)
    {
        const litryn_authored_paragraph_text_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .paragraph = block.owner,
            .text = run.text,
            .selection = selection};
        status = litryn_authored_line_break_plan_create(allocator, &edit, &plan, &disposition,
                                                        &edit_capability, &edit_measurement);
    }
    else if ((request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ||
              request->kind == LITRYN_EDITOR_ACTION_DELETE_FORWARD) &&
             block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE)
    {
        const litryn_authored_text_edit_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE,
            .target = block.owner,
            .selection = selection,
            .line_ending = request->line_ending};
        litryn_editor_action_measurement correction = {0};
        status = litryn_editor_paragraph_correction_plan_create(
            allocator, &edit,
            request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                ? LITRYN_AUTHORED_CORRECTION_BACKWARD
                : LITRYN_AUTHORED_CORRECTION_FORWARD,
            NULL, &plan, &disposition, &edit_capability, &correction);
        if (status == LITRYN_OK)
        {
            edit_measurement = correction.authored_edit;
            memcpy(measurement.correction_boundaries, correction.correction_boundaries,
                   sizeof(measurement.correction_boundaries));
        }
    }
    else if (request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD ||
             request->kind == LITRYN_EDITOR_ACTION_DELETE_FORWARD)
    {
        litryn_authored_paragraph_text_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .paragraph = block.owner,
            .text = request->target.kind == LITRYN_EDITOR_VISUAL_RUN
                        ? run.text
                        : litryn_authored_handle_null(),
            .selection = selection};
        const bool backward = request->kind == LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        bool sole = true;
        if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
        {
            status = sole_text_owner(request->result, edit.paragraph, edit.text, &sole);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!sole && block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
        {
            bool edge = false;
            status = formatted_delete(allocator, &edit, false, backward, &edge, &plan, &disposition,
                                      &edit_capability, &measurement.deletion_ownership,
                                      &edit_measurement, &measurement.deletion);
            if (status == LITRYN_OK && edge)
            {
                bool first = false, last = false, handled;
                litryn_authored_edit_measurement placement = {0};
                status = litryn_authored_paragraph_body_edges_query(&edit, &first, &last,
                                                                    &edit_capability, &placement);
                /* Placement acquires no projection and contributes only body/trivia work. */
                measurement.deletion_ownership.authored_records_inspected +=
                    placement.authored_records_inspected;
                measurement.deletion_ownership.syntax_records_inspected +=
                    placement.syntax_records_inspected;
                measurement.deletion_ownership.source_bytes_copied += placement.source_bytes_copied;
                measurement.deletion_ownership.context_bytes_inspected +=
                    placement.context_bytes_inspected;
                if (status == LITRYN_OK && edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE)
                {
                    edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                    status =
                        resolve_text_edge(allocator, request, &edit, resolution.block, backward,
                                          backward ? first : last, &handled, &plan, &disposition,
                                          &edit_capability, &edit_measurement, &measurement);
                }
            }
            goto plan_ready;
        }
        litryn_authored_delete_domain domain;
        status = litryn_authored_delete_domain_query(allocator, &edit, &domain, &edit_capability,
                                                     &measurement.deletion_ownership);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (edit_capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return publish_unsupported(LITRYN_EDITOR_ACTION_UNSUPPORTED_UNDERLYING_EDIT,
                                       edit_capability, resolution, measurement, out_plan,
                                       out_disposition, out_capability, out_edit_capability,
                                       out_resolution, out_measurement);
        }
        litryn_editor_delete_selection deletion;
        status = litryn_editor_delete_discover(request->source, request->expected_revision,
                                               request->result, edit.text, domain, selection.start,
                                               backward, &deletion, &measurement.deletion.original);
        if (status == LITRYN_OK && deletion.outcome == LITRYN_EDITOR_DELETE_SELECTED &&

            deletion.start == domain.start + domain.suppressed_prefix &&
            deletion.end == domain.end - domain.suppressed_suffix)
        {
            /* Discovery validated the complete original Text and one actual
             * grapheme. No logical survivor remains; retain persistent paragraph
             * meaning through a separate structural plan, never a DELETE proof. */
            edit.selection = (litryn_authored_edit_selection){
                deletion.start, deletion.end - deletion.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
            measurement.deletion.state_bytes = litryn_editor_delete_state_bytes();
            status = litryn_authored_paragraph_clear_stage(allocator, &edit, &plan, &disposition,
                                                           &edit_capability, &edit_measurement);
            goto plan_ready;
        }
        if (status == LITRYN_OK && deletion.outcome == LITRYN_EDITOR_DELETE_SELECTED)
        {
            status = litryn_editor_delete_survivors(request->source, request->expected_revision,
                                                    request->result, edit.text, domain, deletion,
                                                    &deletion, &measurement.deletion.surviving);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        measurement.deletion.state_bytes = litryn_editor_delete_state_bytes();
        if (deletion.outcome == LITRYN_EDITOR_DELETE_EDGE &&
            selection.start == (backward ? domain.start + domain.suppressed_prefix
                                         : domain.end - domain.suppressed_suffix))
        {
            bool attempted;
            status =
                resolve_text_edge(allocator, request, &edit, resolution.block, backward,
                                  backward ? domain.first : domain.last, &attempted, &plan,
                                  &disposition, &edit_capability, &edit_measurement, &measurement);
            if (status != LITRYN_OK || attempted)
            {
                goto plan_ready;
            }
        }
        if (deletion.outcome != LITRYN_EDITOR_DELETE_SELECTED)
        {
            switch (deletion.outcome)
            {
                case LITRYN_EDITOR_DELETE_NONINTERACTIVE:
                    capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_NONINTERACTIVE_TARGET;
                    break;
                case LITRYN_EDITOR_DELETE_NOT_GRAPHEME_BOUNDARY:
                    capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_GRAPHEME_BOUNDARY;
                    break;
                case LITRYN_EDITOR_DELETE_MERGED_SEAM:
                    capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_SEAM;
                    break;
                case LITRYN_EDITOR_DELETE_EDGE:
                    capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_EDGE;
                    break;
                default:
                    capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_DELETION_REPRESENTATION;
                    break;
            }
            return publish_unsupported(capability, LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION,
                                       resolution, measurement, out_plan, out_disposition,
                                       out_capability, out_edit_capability, out_resolution,
                                       out_measurement);
        }
        edit.selection = (litryn_authored_edit_selection){
            deletion.start, deletion.end - deletion.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
        status = litryn_authored_delete_plan_create(
            allocator, &edit, LITRYN_AUTHORED_DELETE_GRAPHEME, false, deletion.retained_prefix,
            &plan, &disposition, &edit_capability, &edit_measurement);
    }
    else if (request->kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK &&
             block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE)
    {
        const litryn_authored_text_edit_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE,
            .target = block.owner,
            .selection = selection,
            .line_ending = request->as.paragraph_break};
        status = litryn_authored_paragraph_position_plan_create(
            allocator, &edit, true, &plan, &disposition, &edit_capability, &edit_measurement);
    }
    else if (request->kind == LITRYN_EDITOR_ACTION_INSERT_LITERAL &&
             (block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH ||
              block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE))
    {
        const litryn_authored_text_edit_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .target_kind = block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE
                               ? LITRYN_AUTHORED_EDIT_BLANKLINE
                               : LITRYN_AUTHORED_EDIT_TEXT,
            .target = block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE ? block.owner : run.text,
            .selection = selection,
            .replacement = request->as.insert_literal.bytes,
            .replacement_length = request->as.insert_literal.length,
            .line_ending = request->line_ending,
        };
        status = litryn_authored_text_edit_plan_create(allocator, &edit, &plan, &disposition,
                                                       &edit_capability, &edit_measurement);
    }
    else if (request->kind == LITRYN_EDITOR_ACTION_PARAGRAPH_BREAK &&
             block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
    {
        const litryn_authored_paragraph_break_request edit = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .paragraph = block.paragraph,
            .text = request->target.kind == LITRYN_EDITOR_VISUAL_RUN
                        ? run.text
                        : litryn_authored_handle_null(),
            .caret = selection,
            .line_ending = request->as.paragraph_break,
        };
        status = litryn_authored_paragraph_break_plan_create(allocator, &edit, &plan, &disposition,
                                                             &edit_capability, &edit_measurement);
    }
    else
    {
        return publish_unsupported(LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK,
                                   LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET, resolution, measurement,
                                   out_plan, out_disposition, out_capability, out_edit_capability,
                                   out_resolution, out_measurement);
    }
plan_ready:
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    measurement.authored_edit = edit_measurement;
    if (disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return publish_unsupported(LITRYN_EDITOR_ACTION_UNSUPPORTED_UNDERLYING_EDIT,
                                   edit_capability, resolution, measurement, out_plan,
                                   out_disposition, out_capability, out_edit_capability,
                                   out_resolution, out_measurement);
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = LITRYN_EDITOR_ACTION_CAPABLE;
    *out_edit_capability = edit_capability;
    *out_resolution = resolution;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}

/* Complete coverage has its own endpoint proof; no same-Text mapping is forged.
 * Projection stays alive through the authentic full-domain Unicode pass and is
 * destroyed on every path. Only the structural planner chooses source bytes. */
static litryn_result complete_paragraph_clear(litryn_allocator allocator,
                                              const litryn_editor_range_action_request *request,
                                              litryn_authored_text_edit_plan **out_plan,
                                              litryn_authored_edit_disposition *out_disposition,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_editor_range_action_measurement *measurement)
{
    litryn_editor_paragraph_clear_selection selected;
    litryn_editor_selection_disposition mapped;
    litryn_result status = litryn_editor_paragraph_clear_resolve_display(
        request->view, request->result, request->source, request->source_id,
        request->expected_revision, request->expected_length, request->visual, &mapped, &selected,
        &measurement->complete_selection);
    if (status != LITRYN_OK || mapped != LITRYN_EDITOR_SELECTION_MAPPED)
    {
        return status;
    }
    const litryn_authored_paragraph_text_request basis = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .paragraph = selected.paragraph,
        .text = litryn_authored_handle_null()};
    litryn_authored_formatted_text context = {0};
    status = litryn_authored_formatted_text_query(allocator, &basis, &context, out_capability,
                                                  &measurement->deletion_ownership);
    if (status != LITRYN_OK || *out_capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    if (selected.endpoints[0].source.position != context.visible_start ||
        selected.endpoints[1].source.position != context.visible_end)
    {
        goto done;
    }
    const litryn_authored_delete_domain domain = {
        .start = context.paragraph.start,
        .end = context.paragraph.start + context.paragraph.length,
        .suppressed_prefix = context.visible_start - context.paragraph.start,
        .suppressed_suffix =
            context.paragraph.start + context.paragraph.length - context.visible_end,
        .projection = context.projection};
    litryn_editor_delete_selection unicode;
    status = litryn_editor_delete_validate_range(request->source, request->expected_revision,
                                                 request->result, litryn_authored_handle_null(),
                                                 domain, context.visible_start, context.visible_end,
                                                 &unicode, &measurement->deletion.original);
    measurement->deletion.state_bytes = litryn_editor_delete_state_bytes();
    if (status != LITRYN_OK || unicode.outcome != LITRYN_EDITOR_DELETE_SELECTED)
    {
        goto done;
    }
    const litryn_authored_paragraph_clear_request clear = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .paragraph = selected.paragraph,
        .endpoints = {selected.endpoints[0].source, selected.endpoints[1].source}};
    status = litryn_authored_paragraph_clear_all_stage(allocator, &clear, out_plan, out_disposition,
                                                       out_capability, &measurement->authored_edit);
done:
    litryn_authored_profile_projection_destroy(context.projection);
    return status;
}

static litryn_result document_range_plan(litryn_allocator allocator,
                                         const litryn_editor_range_action_request *request,
                                         const litryn_editor_selection_range *selected,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_editor_range_action_measurement *work)
{
    const bool replacement = request->operation == LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL;
    const bool deletion = request->operation == LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION;
    const bool breaking = request->operation == LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
    const bool text_only = replacement || breaking;
    if (text_only && ((replacement && request->as.replace_literal.length == 0) ||
                      selected->endpoints[0].target.kind != LITRYN_EDITOR_VISUAL_RUN ||
                      selected->endpoints[1].target.kind != LITRYN_EDITOR_VISUAL_RUN))
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        return LITRYN_OK;
    }
    litryn_authored_edit_measurement *ownership = breaking      ? &work->paragraph_break_ownership
                                                  : deletion    ? &work->deletion_ownership
                                                  : replacement ? &work->replacement_ownership
                                                                : &work->formatting_ownership;
    litryn_editor_delete_pass_measurement *boundaries = breaking ? &work->paragraph_break_boundaries
                                                        : deletion ? &work->deletion.original
                                                        : replacement
                                                            ? &work->replacement_boundaries
                                                            : &work->formatting_boundaries;
    litryn_editor_view_run runs[2] = {0};
    litryn_editor_view_block blocks[2];
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_editor_visual_target target = selected->endpoints[i].target;
        size_t index = target.index;
        if (target.kind == LITRYN_EDITOR_VISUAL_RUN)
        {
            status = litryn_editor_view_run_at(request->view, index, &runs[i]);
            if (status != LITRYN_OK)
            {
                return status;
            }
            ++work->ownership_records_queried;
            index = runs[i].block;
        }
        status = litryn_editor_view_block_at(request->view, index, &blocks[i]);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++work->ownership_records_queried;
    }
    if (text_only && (blocks[0].kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH ||
                      blocks[1].kind != LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH))
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        return LITRYN_OK;
    }
    const litryn_authored_format_range_request format = {
        .first = {.source = request->source,
                  .syntax = request->syntax,
                  .result = request->result,
                  .source_id = request->source_id,
                  .expected_revision = request->expected_revision,
                  .expected_length = request->expected_length,
                  .paragraph = blocks[0].owner,
                  .text = runs[0].text,
                  .selection = {selected->selection.start, selected->selection.length,
                                selected->selection.start_affinity,
                                selected->selection.end_affinity}},
        .last_paragraph = blocks[1].owner,
        .last_text = runs[1].text,
        .roles = {selected->selection.roles[0], selected->selection.roles[1]}};
    litryn_authored_format_range *range = NULL;
    status =
        litryn_authored_format_range_create(allocator, &format, &range, out_capability, ownership);
    if (status != LITRYN_OK || *out_capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const bool document_deletion =
        deletion && (!litryn_authored_handle_equal(blocks[0].owner, blocks[1].owner) ||
                     selected->selection.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
                     selected->selection.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT);
    litryn_editor_range_measurement certified;
    status = litryn_editor_range_certify(
        request->source, request->expected_revision, request->result, runs[0].text, range,
        document_deletion || runs[0].block != runs[1].block,
        deletion      ? LITRYN_EDITOR_RANGE_DELETE
        : replacement ? LITRYN_EDITOR_RANGE_REPLACE
                      : LITRYN_EDITOR_RANGE_CERTIFY,
        replacement ? request->as.replace_literal.bytes : NULL,
        replacement ? request->as.replace_literal.length : 0, out_capability, &certified);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    *boundaries = certified.boundaries;
    if (deletion)
    {
        work->deletion.surviving = certified.surviving;
        work->deletion.state_bytes = certified.state_bytes;
    }
    if (replacement)
    {
        work->replacement_result = certified.replacement;
    }
    if (*out_capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (breaking)
    {
        status = litryn_authored_range_paragraph_break_plan(
            allocator, range, request->as.paragraph_break, out_plan, out_disposition,
            out_capability, &work->authored_edit);
    }
    else if (deletion)
    {
        status = litryn_authored_range_delete_plan(allocator, range, out_plan, out_disposition,
                                                   out_capability, &work->authored_edit);
    }
    else if (replacement)
    {
        bool direct = false, horizontal = true;
        if (litryn_authored_handle_equal(runs[0].text, runs[1].text))
        {
            litryn_authored_node_info owner;
            status = litryn_authored_result_node(request->result, blocks[0].owner, &owner);
            ++work->ownership_records_queried;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            for (size_t i = 0; i < owner.child_count; ++i)
            {
                litryn_authored_handle child;
                status = litryn_authored_result_child(request->result, blocks[0].owner, i, &child);
                ++work->ownership_records_queried;
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                if (litryn_authored_handle_equal(child, runs[0].text))
                {
                    direct = true;
                    break;
                }
            }
        }
        /* Keep the independently certified ordinary path. A wholly horizontal
         * payload can need explicit spelling even when it replaces a whole leaf. */
        const unsigned char *bytes = request->as.replace_literal.bytes;
        for (size_t i = 0; i < request->as.replace_literal.length && horizontal; ++i)
        {
            ++ownership->replacement_bytes_inspected;
            horizontal = horizontal && (bytes[i] == ' ' || bytes[i] == '\t');
        }
        bool whole_horizontal = false;
        if (direct && horizontal)
        {
            litryn_authored_node_info text;
            status = litryn_authored_result_node(request->result, runs[0].text, &text);
            ++work->ownership_records_queried;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            for (size_t i = 0; i < text.origin_count; ++i)
            {
                litryn_authored_origin origin;
                status = litryn_authored_result_origin(request->result, runs[0].text, i, &origin);
                ++work->ownership_records_queried;
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
                {
                    whole_horizontal = format.first.selection.start == origin.start &&
                                       format.first.selection.length == origin.length;
                    break;
                }
            }
        }
        if (direct && !whole_horizontal)
        {
            const litryn_authored_text_edit_request edit = {
                .source = request->source,
                .syntax = request->syntax,
                .result = request->result,
                .source_id = request->source_id,
                .expected_revision = request->expected_revision,
                .expected_length = request->expected_length,
                .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                .target = runs[0].text,
                .selection = format.first.selection,
                .replacement = request->as.replace_literal.bytes,
                .replacement_length = request->as.replace_literal.length};
            status = litryn_authored_text_edit_plan_create(
                allocator, &edit, out_plan, out_disposition, out_capability, &work->authored_edit);
        }
        else
        {
            status = litryn_authored_range_replace_plan(
                allocator, range, request->as.replace_literal.bytes,
                request->as.replace_literal.length, out_plan, out_disposition, out_capability,
                &work->authored_edit);
        }
    }
    else
    {
        status = litryn_authored_format_range_plan(
            allocator, range, request->as.wrapper.kind, request->as.wrapper.state, out_plan,
            out_disposition, out_capability, &work->authored_edit);
    }
done:
    litryn_authored_format_range_destroy(range);
    return status;
}

litryn_result litryn_editor_range_action_plan_create(
    litryn_allocator allocator, const litryn_editor_range_action_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_editor_selection_range *out_range,
    litryn_editor_range_action_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL || out_range == NULL ||
        request->operation < LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER ||
        request->operation > LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK ||
        (request->operation == LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK &&
         (request->as.paragraph_break < LITRYN_AUTHORED_EDIT_LINE_LF ||
          request->as.paragraph_break > LITRYN_AUTHORED_EDIT_LINE_CR)) ||
        (request->operation == LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER &&
         (request->as.wrapper.kind < LITRYN_AUTHORED_WRAPPER_STRONG ||
          request->as.wrapper.kind > LITRYN_AUTHORED_WRAPPER_SUBSCRIPT ||
          request->as.wrapper.state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF ||
          request->as.wrapper.state > LITRYN_AUTHORED_EDIT_WRAPPER_ON)) ||
        (request->operation == LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL &&
         request->as.replace_literal.length != 0 && request->as.replace_literal.bytes == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_edit_validate_state(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_selection_range range;
    litryn_editor_selection_disposition mapping;
    litryn_editor_range_action_measurement measurement = {0};
    status = litryn_editor_selection_resolve_display(
        request->view, request->result, request->source, request->source_id,
        request->expected_revision, request->expected_length, request->visual, &mapping, &range,
        &measurement.selection);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    bool same_text = false;
    if (mapping == LITRYN_EDITOR_SELECTION_MAPPED)
    {
        status =
            litryn_editor_selection_same_text(&range, &same_text, &measurement.selection.extent);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (mapping == LITRYN_EDITOR_SELECTION_MAPPED && !same_text &&
        request->operation == LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION)
    {
        status = complete_paragraph_clear(allocator, request, &plan, &disposition, &capability,
                                          &measurement);
        if (status == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED)
        {
            status = document_range_plan(allocator, request, &range, &plan, &disposition,
                                         &capability, &measurement);
        }
        if (status != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            return status;
        }
    }
    if (mapping == LITRYN_EDITOR_SELECTION_MAPPED &&
        ((!same_text && request->operation == LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER) ||
         request->operation == LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL ||
         request->operation == LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK))
    {
        status = document_range_plan(allocator, request, &range, &plan, &disposition, &capability,
                                     &measurement);
        if (status != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            return status;
        }
    }
    if (mapping == LITRYN_EDITOR_SELECTION_MAPPED && same_text &&
        request->operation != LITRYN_EDITOR_RANGE_ACTION_REPLACE_LITERAL &&
        request->operation != LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK)
    {
        litryn_editor_view_run run;
        status = litryn_editor_view_run_at(request->view, range.endpoints[0].target.index, &run);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_authored_edit_selection selection = {
            .start = range.selection.start,
            .length = range.selection.length,
            .start_affinity = range.selection.start_affinity,
            .end_affinity = range.selection.end_affinity};
        if (request->operation == LITRYN_EDITOR_RANGE_ACTION_DELETE_SELECTION)
        {
            litryn_editor_view_block block;
            status = litryn_editor_view_block_at(request->view, run.block, &block);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_authored_paragraph_text_request edit = {
                .source = request->source,
                .syntax = request->syntax,
                .result = request->result,
                .source_id = request->source_id,
                .expected_revision = request->expected_revision,
                .expected_length = request->expected_length,
                .paragraph = block.owner,
                .text = run.text,
                .selection = selection};
            bool sole = true;
            if (block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
            {
                status = sole_text_owner(request->result, edit.paragraph, edit.text, &sole);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!sole && block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH)
            {
                status = formatted_delete(allocator, &edit, true, false, NULL, &plan, &disposition,
                                          &capability, &measurement.deletion_ownership,
                                          &measurement.authored_edit, &measurement.deletion);
                goto range_plan_ready;
            }
            litryn_authored_delete_domain domain;
            status = litryn_authored_delete_domain_query(allocator, &edit, &domain, &capability,
                                                         &measurement.deletion_ownership);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                litryn_editor_delete_selection deletion;
                status = litryn_editor_delete_validate_range(
                    request->source, request->expected_revision, request->result, run.text, domain,
                    selection.start, selection.start + selection.length, &deletion,
                    &measurement.deletion.original);
                measurement.deletion.state_bytes = litryn_editor_delete_state_bytes();
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (deletion.outcome == LITRYN_EDITOR_DELETE_SELECTED &&
                    deletion.start == domain.start + domain.suppressed_prefix &&
                    deletion.end == domain.end - domain.suppressed_suffix)
                {
                    status = litryn_authored_paragraph_clear_stage(allocator, &edit, &plan,
                                                                   &disposition, &capability,
                                                                   &measurement.authored_edit);
                }
                else
                {
                    if (deletion.outcome == LITRYN_EDITOR_DELETE_SELECTED)
                    {
                        status = litryn_editor_delete_survivors(
                            request->source, request->expected_revision, request->result, run.text,
                            domain, deletion, &deletion, &measurement.deletion.surviving);
                    }
                    if (status == LITRYN_OK && deletion.outcome == LITRYN_EDITOR_DELETE_SELECTED)
                    {
                        status = litryn_authored_delete_plan_create(
                            allocator, &edit, LITRYN_AUTHORED_DELETE_SELECTION, false,
                            deletion.retained_prefix, &plan, &disposition, &capability,
                            &measurement.authored_edit);
                    }
                    else
                    {
                        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                    }
                }
            }
            else if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            }
        }
        else
        {
            litryn_editor_view_block block;
            status = litryn_editor_view_block_at(request->view, run.block, &block);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_authored_paragraph_text_request association = {
                .source = request->source,
                .syntax = request->syntax,
                .result = request->result,
                .source_id = request->source_id,
                .expected_revision = request->expected_revision,
                .expected_length = request->expected_length,
                .paragraph = block.owner,
                .text = run.text,
                .selection = selection};
            litryn_authored_formatted_text formatted = {0};
            status = litryn_authored_formatted_text_query(allocator, &association, &formatted,
                                                          &capability,
                                                          &measurement.formatting_ownership);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto range_plan_ready;
            }
            bool valid = false;
            status = litryn_editor_boundary_validate_range(
                request->source, request->expected_revision, formatted.projection,
                formatted.visible_start, formatted.visible_end, selection.start,
                selection.start + selection.length, &valid, &measurement.formatting_boundaries);
            litryn_authored_profile_projection_destroy(formatted.projection);
            if (status != LITRYN_OK || !valid)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto range_plan_ready;
            }
            const litryn_authored_inline_format_request edit = {
                .source = request->source,
                .syntax = request->syntax,
                .result = request->result,
                .source_id = request->source_id,
                .expected_revision = request->expected_revision,
                .expected_length = request->expected_length,
                .text = run.text,
                .selection = selection,
                .state = request->as.wrapper.state};
            switch (request->as.wrapper.kind)
            {
                case LITRYN_AUTHORED_WRAPPER_STRONG:
                    status =
                        litryn_authored_strong_plan_create(allocator, &edit, &plan, &disposition,
                                                           &capability, &measurement.authored_edit);
                    break;
                case LITRYN_AUTHORED_WRAPPER_EMPHASIS:
                    status = litryn_authored_emphasis_plan_create(allocator, &edit, &plan,
                                                                  &disposition, &capability,
                                                                  &measurement.authored_edit);
                    break;
                case LITRYN_AUTHORED_WRAPPER_STRIKE:
                    status =
                        litryn_authored_strike_plan_create(allocator, &edit, &plan, &disposition,
                                                           &capability, &measurement.authored_edit);
                    break;
                case LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT:
                    status = litryn_authored_superscript_plan_create(allocator, &edit, &plan,
                                                                     &disposition, &capability,
                                                                     &measurement.authored_edit);
                    break;
                case LITRYN_AUTHORED_WRAPPER_SUBSCRIPT:
                    status = litryn_authored_subscript_plan_create(allocator, &edit, &plan,
                                                                   &disposition, &capability,
                                                                   &measurement.authored_edit);
                    break;
                default:
                    return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    range_plan_ready:
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out_range = range;
    }
    if (mapping == LITRYN_EDITOR_SELECTION_MAPPED)
    {
        *out_range = range;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
}
