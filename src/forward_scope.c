#include "forward_target_internal.h"
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result tried = (expression); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

litryn_result litryn_visual_authority_content(const litryn_forward_targets *targets,
                                              const litryn_evaluated_snapshot *view,
                                              const litryn_authored_result *authored, size_t index,
                                              litryn_authored_handle *out)
{
    if (!targets || !view || !authored || !out || index >= targets->authorities.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_visual_authority *authority =
        &((const litryn_visual_authority *)targets->authorities.data)[index];
    if (targets->story_authored)
    {
        if (targets->story_source != view->story_source || targets->story_authored != authored ||
            !litryn_authored_handle_equal(view->story_content, targets->story_content) ||
            view->story_authored != authored ||
            targets->identity.publication != view->identity.publication ||
            targets->identity.evaluation != view->identity.evaluation ||
            targets->identity.revision != view->identity.revision ||
            targets->identity.source_id.value != view->identity.source_id.value ||
            targets->identity.source_length != view->identity.source_length)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
    }
    if (authority->kind == LITRYN_VISUAL_FORWARD_INPUT)
    {
        if (authority->scope.forward >= view->forward_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_content_cursor at = {0};
        const litryn_content_forwarded forward =
            litryn_content_forward_at(view->records.chunks, &at, authority->scope.forward);
        if (forward.repeated)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out = forward.content;
        return LITRYN_OK;
    }
    if (authority->kind != LITRYN_VISUAL_DIRECT_STORY &&
        authority->kind != LITRYN_VISUAL_MARGIN_TEXT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!targets->story_authored ||
        !litryn_authored_handle_equal(authority->scope.content, targets->story_content))
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    litryn_authored_node_info node;
    litryn_result s = litryn_authored_result_node(authored, targets->story_content, &node);
    if (s != LITRYN_OK)
    {
        return s;
    }
    if (node.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = targets->story_content;
    return LITRYN_OK;
}
