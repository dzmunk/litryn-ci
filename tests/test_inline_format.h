/* Inline formatting as the session plans it (app/live_session_format.c, the format command): a
 * format range over the root Content looking through containers, a window at the selection where
 * the whole projection refuses, then ON or OFF for one wrapper kind, its footprint inside the
 * Content's interior. The session's Unicode certification (litryn_editor_range_certify) and
 * effective marks from outside the profile are the session corpus's. */
#ifndef LITRYN_TEST_INLINE_FORMAT_H
#define LITRYN_TEST_INLINE_FORMAT_H

#include "authored_edit.h"

/* One text's selection and the wrapper state asked for it. */
typedef struct test_format_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle text;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_wrapper_state state;
} test_format_request;

static litryn_result
test_inline_format_plan_create(litryn_allocator allocator, litryn_authored_wrapper_kind kind,
                               const test_format_request *request,
                               litryn_authored_text_edit_plan **out_plan,
                               litryn_authored_edit_disposition *out_disposition,
                               litryn_authored_edit_capability *out_capability,
                               litryn_authored_edit_measurement *out_measurement)
{
    if (request == NULL || request->result == NULL || out_plan == NULL || out_disposition == NULL ||
        out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The session's state check: a stale revision or another source is refused before any
     * record of the request's result is read. */
    litryn_result status = litryn_authored_edit_validate_state(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (request->state != LITRYN_AUTHORED_EDIT_WRAPPER_OFF &&
        request->state != LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!request->selection.length)
    {
        /* The session formats no collapsed selection. */
        *out_plan = NULL;
        *out_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        return LITRYN_OK;
    }
    litryn_authored_handle content;
    status = litryn_authored_result_root_content(request->result, &content);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_text_edit_request text = {.source = request->source,
                                                    .syntax = request->syntax,
                                                    .result = request->result,
                                                    .source_id = request->source_id,
                                                    .expected_revision = request->expected_revision,
                                                    .expected_length = request->expected_length,
                                                    .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                                                    .target = request->text,
                                                    .selection = request->selection};
    const litryn_authored_content_scope scope = {
        .content = content, .records = SIZE_MAX, .bytes = SIZE_MAX, .containers = true};
    litryn_authored_format_range *range = NULL;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement work = {0};
    size_t body_start = 0;
    size_t body_end = 0;
    status = litryn_edit_content_interior(&text, scope, &body_start, &body_end, &work, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_authored_content_format_range_create(allocator, &text, request->text, scope,
                                                             &range, &capability, &work);
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
        {
            litryn_authored_content_scope windowed = scope;
            windowed.windowed = true;
            windowed.window_start = request->selection.start;
            windowed.window_end = request->selection.start + request->selection.length;
            litryn_authored_edit_measurement again = {0};
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            status = litryn_authored_content_format_range_create(
                allocator, &text, request->text, windowed, &range, &capability, &again);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, again);
            }
        }
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_authored_format_range_destroy(range);
        if (status == LITRYN_OK)
        {
            *out_plan = NULL;
            *out_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            *out_capability = capability;
            if (out_measurement != NULL)
            {
                *out_measurement = work;
            }
        }
        return status;
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_measurement planned = {0};
    status = litryn_authored_format_range_plan(allocator, range, kind, request->state, &plan,
                                               &disposition, &capability, &planned);
    litryn_authored_format_range_destroy(range);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    if (plan != NULL)
    {
        size_t start = 0;
        size_t length = 0;
        status = litryn_authored_text_edit_plan_footprint(plan, &start, &length);
        if (status == LITRYN_OK &&
            (start < body_start || start > body_end || length > body_end - start))
        {
            litryn_authored_text_edit_plan_destroy(plan);
            plan = NULL;
            disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        }
        else if (status != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(plan);
            return status;
        }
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

static litryn_result test_inline_format_plan_create_strong(
    litryn_allocator allocator, const test_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return test_inline_format_plan_create(allocator, LITRYN_AUTHORED_WRAPPER_STRONG, request,
                                          out_plan, out_disposition, out_capability,
                                          out_measurement);
}

static litryn_result test_inline_format_plan_create_emphasis(
    litryn_allocator allocator, const test_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return test_inline_format_plan_create(allocator, LITRYN_AUTHORED_WRAPPER_EMPHASIS, request,
                                          out_plan, out_disposition, out_capability,
                                          out_measurement);
}

#endif
