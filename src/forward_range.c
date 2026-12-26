#include "forward_range.h"

static litryn_result
range_plan(litryn_allocator allocator, const litryn_forward_targets *targets,
           const litryn_evaluated_view *view, const litryn_source *source,
           const litryn_syntax_tree *syntax, const litryn_authored_result *authored, size_t first,
           size_t last, litryn_authored_edit_selection selection, unsigned action,
           litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
           litryn_forward_limits limits, litryn_authored_text_edit_plan **out_plan,
           litryn_authored_edit_disposition *out_disposition,
           litryn_authored_edit_capability *out_capability,
           litryn_authored_edit_measurement *out_work, litryn_editor_range_measurement *out_unicode)
{
    if (!litryn_allocator_is_valid(allocator) || !out_plan || !out_disposition || !out_capability ||
        !out_work || !out_unicode || !selection.length || action > 1 || (action && length) ||
        (!bytes && length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_forward_range_authority authority;
    litryn_result status = litryn_forward_range_authority_get(targets, view, source, authored,
                                                              first, last, &authority);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_evaluated_snapshot snapshot;
    status = litryn_evaluated_get(view, &snapshot);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* The objects its publication realized (an artwork's use among them is no call to the
     * planners), near the range's first end. */
    const litryn_forward_nearby near = {.targets = targets, .at = first};
    const litryn_authored_realized realized = litryn_forward_realized(&near);
    const litryn_authored_text_edit_request request = {
        .realized = realized,
        .source = source,
        .syntax = syntax,
        .result = authored,
        .source_id = snapshot.identity.source_id,
        .expected_revision = snapshot.identity.revision,
        .expected_length = snapshot.identity.source_length,
        .target = authority.text[0],
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .selection = selection};
    /* Structure a separator parts from the range is an opaque neighbour, for deletion,
     * replacement and Enter alike. */
    const litryn_authored_content_scope scope = {.content = authority.content,
                                                 .records = limits.planner_records,
                                                 .bytes = limits.planner_bytes,
                                                 .windowed = true,
                                                 .window_start = selection.start,
                                                 .window_end = selection.start + selection.length,
                                                 .realized = realized};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement acquired = {0};
    litryn_editor_range_measurement unicode = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    size_t body_start;
    size_t body_end;
    status =
        litryn_edit_content_interior(&request, scope, &body_start, &body_end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    {
        /* A range holding a whole inline object (LANGUAGE §5) is deleted by the anchored
         * planner, never replaced or broken; one ending at an object's own stop holds it. */
        bool anchored = false;
        status =
            action && !length
                ? litryn_authored_anchored_break_plan(allocator, &request, scope, ending, &anchored,
                                                      &plan, &disposition, &capability, &acquired)
                : litryn_authored_anchored_delete_plan(allocator, &request, scope, &anchored, &plan,
                                                       &disposition, &capability, &acquired);
        if (status == LITRYN_OK && anchored)
        {
            if (length)
            {
                litryn_authored_text_edit_plan_destroy(plan);
                plan = NULL;
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            }
            status = litryn_edit_include_edit_measurement(&work, acquired);
            goto planned;
        }
        if (status == LITRYN_OK &&
            (litryn_forward_target_at(targets, NULL, first).kind == LITRYN_FORWARD_TARGET_OBJECT ||
             litryn_forward_target_at(targets, NULL, last).kind == LITRYN_FORWARD_TARGET_OBJECT))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    if (!action)
    {
        /* Only the space a comment line's line endings read as, deleted or typed over: the texts
         * join and the comment's lines move aside (litryn_authored_comment_space_plan). */
        litryn_edit_comment_cover cover;
        status = litryn_edit_comment_cover_of(source, snapshot.identity.revision, syntax,
                                              selection.start, selection.start + selection.length,
                                              true, &cover, &work);
        if (status == LITRYN_OK && cover == LITRYN_EDIT_COMMENTS_SPACE)
        {
            litryn_authored_text_edit_request spaced = request;
            spaced.replacement = bytes;
            spaced.replacement_length = length;
            status = litryn_authored_comment_space_plan(allocator, &spaced, &scope, &plan,
                                                        &disposition, &capability, &acquired);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, acquired);
            }
            goto planned;
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (!action)
    {
        /* Emptying a heading, an item or a caption: refused; a written cell's `{}`, a bare cell's
         * text `\cell{}`. */
        bool emptied = false;
        status = length
                     ? LITRYN_OK
                     : litryn_authored_container_delete_plan(allocator, &request, authority.text[1],
                                                             scope, &emptied, &plan, &disposition,
                                                             &capability, &acquired);
        if (status == LITRYN_OK && emptied)
        {
            status = litryn_edit_include_edit_measurement(&work, acquired);
            goto planned;
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        /* Across a block's or a wrapper's paragraphs, or whole ones among others, deleted or typed
         * over: the flow planner's. */
        litryn_authored_text_edit_request typed = request;
        typed.replacement = bytes;
        typed.replacement_length = length;
        bool flow = false;
        status =
            litryn_authored_flow_delete_plan(allocator, &typed, authority.text[1], scope, &flow,
                                             &plan, &disposition, &capability, &acquired);
        if (status == LITRYN_OK && flow)
        {
            status = litryn_edit_include_edit_measurement(&work, acquired);
            goto planned;
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    status = litryn_authored_content_format_range_create(allocator, &request, authority.text[1],
                                                         scope, &range, &capability, &acquired);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, acquired);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    bool complete_paragraph = false;
    if (!action && !length && litryn_authored_format_range_count(range) == 1)
    {
        const litryn_authored_formatted_text *paragraph;
        size_t start;
        size_t end;
        status = litryn_authored_format_range_paragraph(range, 0, &paragraph, &start, &end);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        complete_paragraph = start == paragraph->visible_start && end == paragraph->visible_end;
    }
    status = litryn_editor_range_certify(
        source, snapshot.identity.revision, authored, authority.text[0], range,
        complete_paragraph || litryn_authored_format_range_count(range) > 1,
        action   ? LITRYN_EDITOR_RANGE_CERTIFY
        : length ? LITRYN_EDITOR_RANGE_REPLACE
                 : LITRYN_EDITOR_RANGE_DELETE,
        bytes, length, &capability, &unicode);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (action)
    {
        status = litryn_authored_range_paragraph_break_plan(allocator, range, ending, &plan,
                                                            &disposition, &capability, &acquired);
    }
    else if (length)
    {
        status = litryn_authored_range_replace_plan(allocator, range, bytes, length, &plan,
                                                    &disposition, &capability, &acquired);
    }
    else if (first == last && !complete_paragraph)
    {
        /* Same-Text edits retain their existing literal/shielding policy. The
         * range above certifies Unicode boundaries and the survivor seam; the
         * cross-owner splice policy is intentionally more restrictive. */
        status = litryn_authored_content_text_plan_create(allocator, &request, scope, &plan,
                                                          &disposition, &capability, &acquired);
        /* A whole Text owner beside other text of its paragraph (`d` in `a\strong{bc}d`): the
         * same-Text planner keeps no empty Text, so the range planner deletes it, and with it a
         * wrapper left with no text (`bc` there leaves `ad`; EDITING "Inside fixed
         * formatting"). */
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            plan = NULL;
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            status = litryn_edit_include_edit_measurement(&work, acquired);
            acquired = (litryn_authored_edit_measurement){0};
            if (status == LITRYN_OK)
            {
                status = litryn_authored_range_delete_plan(allocator, range, &plan, &disposition,
                                                           &capability, &acquired);
            }
        }
    }
    else
    {
        status = litryn_authored_range_delete_plan(allocator, range, &plan, &disposition,
                                                   &capability, &acquired);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, acquired);
    }
planned:
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    size_t start;
    size_t footprint;
    status = litryn_authored_text_edit_plan_footprint(plan, &start, &footprint);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (start < body_start || start > body_end || footprint > body_end - start)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    }
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (edit.start < body_start || edit.start > body_end ||
            edit.delete_length > body_end - edit.start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        }
    }
done:
    litryn_authored_format_range_destroy(range);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.syntax_records_inspected > scope.records ||
                                work.profile_contexts_inspected > scope.records ||
                                work.profile_events_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        }
        if (disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
        {
            *out_plan = plan;
            plan = NULL;
        }
        else
        {
            *out_plan = NULL;
        }
        *out_disposition = disposition;
        *out_capability = capability;
        *out_work = work;
        *out_unicode = unicode;
    }
    litryn_authored_text_edit_plan_destroy(plan);
    return status;
}

litryn_result litryn_forward_range_plan(
    litryn_allocator allocator, const litryn_forward_targets *targets,
    const litryn_evaluated_view *view, const litryn_source *source,
    const litryn_syntax_tree *syntax, const litryn_authored_result *authored, size_t first,
    size_t last, litryn_authored_edit_selection selection, unsigned action,
    litryn_authored_edit_line_ending ending, const void *bytes, size_t length,
    litryn_forward_limits limits, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work,
    litryn_editor_range_measurement *out_unicode)
{
    const litryn_result s = range_plan(
        allocator, targets, view, source, syntax, authored, first, last, selection, action, ending,
        bytes, length, limits, out_plan, out_disposition, out_capability, out_work, out_unicode);
    return s == LITRYN_OK ? litryn_forward_comments_kept(source, syntax, selection, out_plan,
                                                         out_disposition, out_capability)
                          : s;
}
