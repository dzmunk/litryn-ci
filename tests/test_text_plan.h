/* The same scoped Text query as in the session, over the fixture's root Content. */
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

/* The transition a prepared plan's commit gives a source at old_revision and old_length: each
 * edit's span and inserted length, in changes[0, capacity). */
static inline litryn_result test_plan_transition(const litryn_source_edit *edits, size_t count,
                                                 litryn_u64 old_revision, size_t old_length,
                                                 litryn_text_change *changes, size_t capacity,
                                                 litryn_text_transition *out)
{
    size_t length = old_length;
    if (count == 0 || count > capacity || out == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_source_edit edit = edits[i];
        changes[i] = (litryn_text_change){edit.start, edit.delete_length, edit.insert_length};
        length = length - edit.delete_length + edit.insert_length;
    }
    *out = (litryn_text_transition){old_revision, old_revision + 1, old_length,
                                    length,       changes,          count};
    return LITRYN_OK;
}

#endif
