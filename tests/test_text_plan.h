/* Text replacement and paragraph structure as the session plans them (src/forward_targets.c): a
 * Text target's replacement through the scoped text planner; a paragraph start or a blank line
 * through the structure planner's REPLACE; Enter (BREAK) and Backspace or Delete at a
 * paragraph's edge (DELETE_BACKWARD, DELETE_FORWARD) through the structure planner; each over
 * the root Content. */
#ifndef LITRYN_TEST_TEXT_PLAN_H
#define LITRYN_TEST_TEXT_PLAN_H

#include "authored_edit.h"

#include <stdint.h>

static litryn_result test_root_scope(const litryn_authored_text_edit_request *request,
                                     litryn_authored_content_scope *out)
{
    if (request == NULL || request->result == NULL)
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
    litryn_authored_handle content;
    status = litryn_authored_result_root_content(request->result, &content);
    if (status == LITRYN_OK)
    {
        *out = (litryn_authored_content_scope){
            .content = content, .records = SIZE_MAX, .bytes = SIZE_MAX};
    }
    return status;
}

static litryn_result test_text_plan_create(litryn_allocator allocator,
                                           const litryn_authored_text_edit_request *request,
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
    litryn_authored_content_scope scope;
    const litryn_result status = test_root_scope(request, &scope);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (request->target_kind == LITRYN_AUTHORED_EDIT_TEXT)
    {
        return litryn_authored_content_text_plan_create(
            allocator, request, scope, out_plan, out_disposition, out_capability, out_measurement);
    }
    return litryn_authored_content_structure_plan_create(
        allocator, request, scope, LITRYN_AUTHORED_CONTENT_REPLACE, out_plan, out_disposition,
        out_capability, out_measurement);
}

/* Enter, Backspace or Delete at the request's caret (or Enter over its Text range). */
static inline litryn_result test_structure_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_action action, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (request == NULL || request->result == NULL || out_plan == NULL || out_disposition == NULL ||
        out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_content_scope scope;
    const litryn_result status = test_root_scope(request, &scope);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_authored_content_structure_plan_create(allocator, request, scope, action,
                                                         out_plan, out_disposition, out_capability,
                                                         out_measurement);
}

/* The caret a join is asked at: the start of `paragraph`'s displayed text (Backspace there joins
 * it to the paragraph before), or with `end` its end (Delete there joins the one after). The
 * request's target and selection are set; its other fields are the caller's. */
static inline litryn_result test_join_caret(litryn_authored_text_edit_request *request,
                                            litryn_authored_handle paragraph, bool end)
{
    const litryn_authored_paragraph_text_request query = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .paragraph = paragraph,
        .text = litryn_authored_handle_null()};
    litryn_authored_formatted_text formatted = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement work = {0};
    /* The paragraph's displayed text as the session's planners read it, in the root Content. */
    litryn_authored_content_scope scope;
    litryn_result status = test_root_scope(request, &scope);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_formatted_text_query(litryn_allocator_system(), &query, &scope,
                                                      &formatted, &capability, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_profile_projection_destroy(formatted.projection);
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE ||
        formatted.visible_start >= formatted.visible_end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_edit_affinity affinity =
        end ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    request->target_kind = LITRYN_AUTHORED_EDIT_TEXT;
    request->target = end ? formatted.visible_end_text : formatted.visible_start_text;
    request->selection = (litryn_authored_edit_selection){
        end ? formatted.visible_end : formatted.visible_start, 0, affinity, affinity};
    request->replacement = NULL;
    request->replacement_length = 0;
    return LITRYN_OK;
}

/* A plan's collapsed Text post-selection as a caret; INVALID_ARGUMENT for a range, an end beside
 * structure, or differing affinities. */
static inline litryn_result test_plan_caret(const litryn_authored_text_edit_plan *plan,
                                            litryn_authored_edit_caret *out)
{
    litryn_authored_edit_post_selection post;
    litryn_result status = litryn_authored_text_edit_plan_post_selection(plan, &post);
    if (status != LITRYN_OK || out == NULL || post.length != 0 ||
        post.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        post.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT || post.start_affinity != post.end_affinity)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_authored_edit_caret){post.source_id, post.revision, post.start,
                                        post.start_affinity};
    return LITRYN_OK;
}

/* The transition a prepared plan's commit gives a source at old_revision and old_length: each
 * edit's span and inserted length, in changes[0, capacity). */
static inline litryn_result test_plan_transition(const litryn_authored_text_edit_plan *plan,
                                                 litryn_u64 old_revision, size_t old_length,
                                                 litryn_text_change *changes, size_t capacity,
                                                 litryn_text_transition *out)
{
    const size_t count = litryn_authored_text_edit_plan_edit_count(plan);
    size_t length = old_length;
    if (count == 0 || count > capacity || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        litryn_source_edit edit;
        litryn_result status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (status != LITRYN_OK)
        {
            return status;
        }
        changes[i] = (litryn_text_change){edit.start, edit.delete_length, edit.insert_length};
        length = length - edit.delete_length + edit.insert_length;
    }
    *out = (litryn_text_transition){old_revision, old_revision + 1, old_length,
                                    length,       changes,          count};
    return LITRYN_OK;
}

#endif
