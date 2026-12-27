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

static bool holds(litryn_authored_origin outer, litryn_authored_origin inner)
{
    return outer.length && outer.source_entry == inner.source_entry && inner.start >= outer.start &&
           inner.length <= outer.length && inner.start - outer.start <= outer.length - inner.length;
}

/* A scope whose body holds paragraphs of its text owner's flow: a \block, a \quote, a \title, an
 * \author, an \item, a \cell or a \row of bare cells (*row); and a \list or a \table, whose body
 * holds those alone (*holder false). An inline body holds no blank line (LANGUAGE §12). */
static bool flow_scope_name(const char *name, size_t length, bool *holder, bool *row)
{
    static const char *const names[] = {"list",  "table",  "row",  "block", "quote",
                                        "title", "author", "item", "cell"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i)
    {
        if (strlen(names[i]) == length && !memcmp(name, names[i], length))
        {
            *holder = i > 1;
            *row = i == 2;
            return true;
        }
    }
    return false;
}

/* The body of `call`, a flow scope, when it holds `marker`: *found, and whether it is a `holder` of
 * paragraphs, a \row's or not. */
static litryn_result scope_body(const litryn_source *source, const litryn_authored_result *a,
                                litryn_authored_handle call, litryn_authored_origin marker,
                                litryn_authored_handle *body, bool *holder, bool *row, bool *found)
{
    *found = false;
    litryn_authored_node_info cn;
    litryn_authored_origin whole;
    TRY(litryn_authored_result_node(a, call, &cn));
    if (cn.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    TRY(litryn_edit_node_whole(a, call, &whole));
    if (!holds(whole, marker))
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info info;
    size_t segments = 0;
    litryn_authored_origin name;
    char spelled[6];
    TRY(litryn_authored_result_construct(a, call, &info));
    if (!info.has_name ||
        litryn_authored_result_name_segment_count(a, info.name, &segments) != LITRYN_OK ||
        segments != 1 || litryn_authored_result_name_segment(a, info.name, 0, &name) != LITRYN_OK ||
        name.length < 3 || name.length > 6 || name.source_entry != 0 ||
        litryn_source_copy(source, litryn_source_revision(source), name.start, name.length,
                           spelled) != LITRYN_OK ||
        !flow_scope_name(spelled, name.length, holder, row))
    {
        return LITRYN_OK;
    }
    for (size_t e = 0; !*found && e < cn.entry_count; ++e)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(a, call, e, &entry));
        litryn_authored_node_info en;
        TRY(litryn_authored_result_node(a, entry.target, &en));
        if (en.kind != LITRYN_AUTHORED_CONTENT)
        {
            continue;
        }
        TRY(litryn_edit_node_whole(a, entry.target, &whole));
        if (holds(whole, marker))
        {
            *body = entry.target;
            *found = true;
        }
    }
    return LITRYN_OK;
}

/* The Content that owns `marker` among `content` and the bodies of the flow scopes
 * standing in its paragraphs (LANGUAGE §6: a text owner's text may be wrapped in blocks);
 * `content` itself when the marker is not inside one. *row: it is a \row's, of bare cells. */
litryn_result litryn_forward_block_content(const litryn_source *source,
                                           const litryn_authored_result *a,
                                           litryn_authored_handle content,
                                           litryn_authored_origin marker,
                                           litryn_authored_handle *out, bool *row,
                                           litryn_authored_edit_measurement *work)
{
    *out = content;
    *row = false;
    litryn_authored_handle at = content;
    for (unsigned depth = 0; depth < 32; ++depth)
    {
        /* Only the child containing the marker can introduce its scope. The same
         * ordered descent as a range edit finds that child even when every paragraph
         * has the same logical text offset. Check containment before following a body. */
        litryn_authored_handle child;
        size_t index;
        TRY(litryn_edit_range_flow_child(a, at, marker.start, &child, &index, work));
        if (!litryn_authored_handle_is_valid(child))
        {
            return LITRYN_OK;
        }
        litryn_authored_node_info cn;
        TRY(litryn_authored_result_node(a, child, &cn));
        if (cn.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            litryn_authored_origin whole;
            TRY(litryn_edit_node_whole(a, child, &whole));
            if (!holds(whole, marker))
            {
                return LITRYN_OK;
            }
            TRY(litryn_edit_range_flow_child(a, child, marker.start, &child, &index, work));
            if (!litryn_authored_handle_is_valid(child))
            {
                return LITRYN_OK;
            }
        }
        bool deeper = false, holder = false, bare = false;
        litryn_authored_handle body = litryn_authored_handle_null();
        TRY(scope_body(source, a, child, marker, &body, &holder, &bare, &deeper));
        if (!deeper)
        {
            return LITRYN_OK;
        }
        at = body;
        *out = holder ? body : *out;
        *row = holder ? bare : *row;
    }
    return LITRYN_OK;
}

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
