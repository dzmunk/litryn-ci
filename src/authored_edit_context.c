#include "authored_edit_context.h"
#include "authored_edit.h"
#include "authored_edit_private.h"
#include "source_cursor.h"
#include "space_kind.h"
#include "syntax_internal.h"
#include <string.h>

/* Skip only the native presentation input, never a value or unresolved call. */
bool litryn_edit_presentation_content(const litryn_authored_text_edit_request *request,
                                      size_t entry, litryn_authored_edit_measurement *work,
                                      size_t limit, bool *limited)
{
    if (work->syntax_records_inspected >= limit)
    {
        *limited = true;
        return false;
    }
    const size_t parent = litryn_syntax_parent_entry(request->syntax, entry);
    const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, parent);
    ++work->syntax_records_inspected;
    if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
        record->as.node.kind != LITRYN_SYNTAX_CONSTRUCT)
    {
        return false;
    }
    /* The shared reader publishes the qualified name immediately after its
     * command marker. The name's whole range proves exact unqualified identity. */
    for (size_t i = parent + 1 + record->as.node.metadata; i < parent + record->as.node.entries;)
    {
        if (work->syntax_records_inspected >= limit)
        {
            *limited = true;
            return false;
        }
        const litryn_syntax_record *child = litryn_syntax_record_at(request->syntax, i);
        ++work->syntax_records_inspected;
        if (child->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            return false;
        }
        if (child->as.node.kind == LITRYN_SYNTAX_QUALIFIED_NAME)
        {
            /* Native scopes with one Content body whose text is authored directly. */
            static const char *const scopes[] = {
                "format",  "color",   "block", "heading", "link",   "list",  "item", "figure",
                "caption", "nobreak", "quote", "title",   "author", "table", "row",  "cell"};
            unsigned char name[sizeof("caption") - 1];
            const size_t length = child->as.node.length;
            if (length > sizeof(name))
            {
                return false;
            }
            work->source_bytes_copied += length;
            work->context_bytes_inspected += length;
            if (litryn_source_copy(request->source, request->expected_revision,
                                   litryn_edit_record_start(request->syntax, i), length,
                                   name) != LITRYN_OK)
            {
                return false;
            }
            for (size_t scope = 0; scope < sizeof(scopes) / sizeof(scopes[0]); ++scope)
            {
                if (strlen(scopes[scope]) == length && !memcmp(name, scopes[scope], length))
                {
                    return true;
                }
            }
            return false;
        }
        i += child->as.node.entries;
    }
    return false;
}

litryn_result litryn_edit_node_whole(const litryn_authored_result *result,
                                     litryn_authored_handle node, litryn_authored_origin *out)
{
    litryn_authored_node_info info;
    if (litryn_authored_result_node(result, node, &info) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        if (litryn_authored_result_origin(result, node, i, &origin) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            *out = origin;
            return LITRYN_OK;
        }
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The body of the document's root content. */
static litryn_result root_content(const litryn_authored_result *result,
                                  litryn_authored_handle *out_body,
                                  litryn_authored_origin *out_origin)
{
    if (out_body == NULL || out_origin == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_result_root_content(result, out_body);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_edit_node_whole(result, *out_body, out_origin);
}

litryn_result litryn_edit_leaf_at(const litryn_syntax_tree *syntax, size_t position,
                                  size_t *out_entry, litryn_authored_edit_measurement *measurement)
{
    size_t entry;
    const litryn_syntax_record *record;
    if (position >= syntax->source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    entry = litryn_blocks_find(&syntax->records, 0, position);
    record = litryn_syntax_record_at(syntax, entry);
    ++measurement->syntax_records_inspected;
    if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
        !record->as.node.owns_bytes || position < litryn_edit_record_start(syntax, entry) ||
        position - litryn_edit_record_start(syntax, entry) >= record->as.node.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = entry;
    return LITRYN_OK;
}

static bool fragment_kind_matches(litryn_authored_text_fragment_kind fragment,
                                  litryn_syntax_kind syntax)
{
    if (fragment == LITRYN_AUTHORED_TEXT_LITERAL_BYTES ||
        fragment == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE)
    {
        return syntax == LITRYN_SYNTAX_RAW_CONTENT;
    }
    if (fragment == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
    {
        return syntax == LITRYN_SYNTAX_PROSE_ESCAPE;
    }
    if (fragment == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
    {
        return syntax == LITRYN_SYNTAX_SOFT_NEWLINE;
    }
    return false;
}

static litryn_result validate_fragment_syntax(const litryn_syntax_tree *syntax,
                                              litryn_authored_text_fragment fragment,
                                              litryn_authored_edit_measurement *measurement,
                                              size_t limit)
{
    size_t position = fragment.origin.start;
    const size_t end = position + fragment.origin.length;
    if (fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
        fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
    {
        if (measurement->syntax_records_inspected > limit ||
            limit - measurement->syntax_records_inspected < 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t leaf;
        litryn_result status = litryn_edit_leaf_at(syntax, position, &leaf, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const size_t owner = litryn_syntax_parent_entry(syntax, leaf);
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, owner);
        ++measurement->syntax_records_inspected;
        return record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
                       record->as.node.kind == (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK
                                                    ? LITRYN_SYNTAX_NEWLINE
                                                    : LITRYN_SYNTAX_SPACE) &&
                       record->as.node.flags == 0 &&
                       litryn_edit_record_start(syntax, owner) == position &&
                       record->as.node.length == fragment.origin.length &&
                       (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK
                            ? fragment.value == '\n'
                            : litryn_space_scalar_valid(fragment.value)) &&
                       !fragment.has_secondary_origin
                   ? LITRYN_OK
                   : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (position < end)
    {
        if (measurement->syntax_records_inspected >= limit)
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t entry;
        const litryn_syntax_record *record;
        size_t start;
        size_t next;
        litryn_result status = litryn_edit_leaf_at(syntax, position, &entry, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        record = litryn_syntax_record_at(syntax, entry);
        start = litryn_edit_record_start(syntax, entry);
        if (!fragment_kind_matches(fragment.kind, record->as.node.kind) ||
            !litryn_edit_add_size(start, record->as.node.length, &next) || next <= position)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        position = next < end ? next : end;
    }
    return LITRYN_OK;
}

/* Range queries prune the path, but only real ownership edges and exact handle
 * equality prove membership. Never cross a generic invocation or a value node. */
static litryn_result scoped_owner(const litryn_authored_text_edit_request *request,
                                  litryn_authored_content_scope scope,
                                  litryn_authored_edit_measurement *work, bool *found)
{
    litryn_authored_origin target;
    litryn_result status = litryn_edit_node_whole(request->result, request->target, &target);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_handle current = scope.content;
    if (work->authored_records_inspected >= scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t remaining = scope.records - work->authored_records_inspected;
    *found = false;
    for (;;)
    {
        if (remaining == 0)
        {
            return LITRYN_ERROR_LIMIT;
        }
        --remaining;
        ++work->authored_records_inspected;
        if (litryn_authored_handle_equal(current, request->target))
        {
            *found = true;
            return LITRYN_OK;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(request->result, current, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool style = false;
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(request->result, current, &construct);
            if (status != LITRYN_OK)
            {
                return status;
            }
            style = litryn_authored_core_scope(construct.core_form) && construct.complete;
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT && info.kind != LITRYN_AUTHORED_PARAGRAPH &&
            info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
            info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE &&
            info.kind != LITRYN_AUTHORED_SUPERSCRIPT && info.kind != LITRYN_AUTHORED_SUBSCRIPT &&
            !style)
        {
            return LITRYN_OK;
        }
        litryn_authored_handle next = litryn_authored_handle_null();
        size_t first = 0;
        size_t end = style ? info.entry_count : info.child_count;
        /* Lowered child ownership is in disjoint source order. A nonempty
         * target can belong only to the first child ending after its start.
         * Keep entry/value traversal and empty-boundary ambiguity separate. */
        if (!style && target.length)
        {
            size_t high = end;
            while (first < high)
            {
                if (remaining == 0)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                --remaining;
                ++work->authored_records_inspected;
                const size_t middle = first + (high - first) / 2;
                litryn_authored_handle child;
                litryn_authored_origin origin;
                status = litryn_authored_result_child(request->result, current, middle, &child);
                if (status == LITRYN_OK)
                {
                    status = litryn_edit_node_whole(request->result, child, &origin);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (origin.source_entry != target.source_entry)
                {
                    return LITRYN_OK;
                }
                if (origin.start <= target.start && target.start - origin.start >= origin.length)
                {
                    first = middle + 1;
                }
                else
                {
                    high = middle;
                }
            }
            end = first < end ? first + 1 : first;
        }
        for (size_t i = first; i < end; ++i)
        {
            if (remaining == 0)
            {
                return LITRYN_ERROR_LIMIT;
            }
            --remaining;
            ++work->authored_records_inspected;
            litryn_authored_handle child;
            litryn_authored_origin origin;
            if (style)
            {
                litryn_authored_entry entry;
                status = litryn_authored_result_entry(request->result, current, i, &entry);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                {
                    continue;
                }
                child = entry.target;
            }
            else
            {
                status = litryn_authored_result_child(request->result, current, i, &child);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_edit_node_whole(request->result, child, &origin);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.source_entry == target.source_entry && origin.start <= target.start &&
                target.start - origin.start <= origin.length &&
                target.length <= origin.length - (target.start - origin.start))
            {
                if (litryn_authored_handle_is_valid(next))
                {
                    return LITRYN_OK;
                }
                next = child;
            }
        }
        if (!litryn_authored_handle_is_valid(next))
        {
            return LITRYN_OK;
        }
        current = next;
    }
}

/* Whether [from, to) between two fragments of a Text holds comment lines and only the whitespace
 * beside them: comment lines inside a paragraph (LANGUAGE: in text a line beginning `-- ` is
 * one) are the one hole a Text holds. Their bytes are the context's, and no edit may touch a
 * comment (litryn_edit_comment_join). */
static litryn_result comment_hole(const litryn_authored_text_edit_request *request, size_t from,
                                  size_t to, bool *out, litryn_authored_edit_measurement *work)
{
    *out = false;
    for (size_t at = from; at < to;)
    {
        unsigned char byte;
        litryn_result status =
            litryn_edit_source_byte(request->source, request->expected_revision, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n')
        {
            ++at;
            continue;
        }
        size_t leaf;
        status = litryn_edit_leaf_at(request->syntax, at, &leaf, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, leaf);
        if (record->as.node.kind != LITRYN_SYNTAX_COMMENT ||
            litryn_edit_record_start(request->syntax, leaf) != at ||
            record->as.node.length > to - at)
        {
            *out = false;
            return LITRYN_OK;
        }
        *out = true;
        at += record->as.node.length;
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_find_scoped_text_context(const litryn_authored_text_edit_request *request,
                                                   litryn_allocator allocator,
                                                   const litryn_authored_content_scope *scope,
                                                   litryn_edit_text_context *context,
                                                   litryn_authored_edit_measurement *measurement,
                                                   litryn_authored_edit_capability *capability)
{
    litryn_authored_node_info info;
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    size_t fragment_bytes;
    size_t first_leaf = LITRYN_SYNTAX_NONE;
    litryn_result status = litryn_authored_result_node(request->result, request->target, &info);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_TEXT)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        return LITRYN_OK;
    }
    if (scope != NULL)
    {
        litryn_authored_node_info body_info;
        status = litryn_authored_result_node(request->result, scope->content, &body_info);
        if (status != LITRYN_OK || body_info.kind != LITRYN_AUTHORED_CONTENT || !scope->records ||
            !scope->bytes)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        bool found;
        status = scoped_owner(request, *scope, measurement, &found);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!found)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            return LITRYN_OK;
        }
    }
    if ((info.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                       LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) !=
            0 ||
        info.issue_count != 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
        return LITRYN_OK;
    }
    status = litryn_authored_result_text_fragment_count(request->result, request->target,
                                                        &context->fragment_count);
    if (status != LITRYN_OK || context->fragment_count == 0 ||
        context->fragment_count > SIZE_MAX / sizeof(*context->fragments))
    {
        return status == LITRYN_OK ? LITRYN_ERROR_OVERFLOW : status;
    }
    fragment_bytes = context->fragment_count * sizeof(*context->fragments);
    if (scope != NULL &&
        (context->fragment_count > scope->records || fragment_bytes > scope->bytes))
    {
        context->fragment_count = 0;
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_edit_allocate_counted(allocator, fragment_bytes,
                                          alignof(litryn_authored_text_fragment),
                                          (void **)&context->fragments, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < context->fragment_count; ++i)
    {
        litryn_authored_text_fragment *fragment = &context->fragments[i];
        status =
            litryn_authored_result_text_fragment(request->result, request->target, i, fragment);
        ++measurement->text_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (fragment->kind == LITRYN_AUTHORED_TEXT_INVALID || fragment->origin.source_entry != 0 ||
            fragment->origin.length == 0 || (i != 0 && fragment->origin.start < context->end) ||
            fragment->origin.length > SIZE_MAX - fragment->origin.start)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
            return LITRYN_OK;
        }
        /* A literal-group payload has no visual edit proof (Source only). */
        if (fragment->kind == LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            return LITRYN_OK;
        }
        if (i == 0)
        {
            context->start = fragment->origin.start;
        }
        else if (scope != NULL && fragment->origin.start != context->end)
        {
            bool hole = false;
            status =
                comment_hole(request, context->end, fragment->origin.start, &hole, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!hole)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                return LITRYN_OK;
            }
        }
        context->end = fragment->origin.start + fragment->origin.length;
        context->hard_break_projection |= fragment->kind == LITRYN_AUTHORED_TEXT_HARD_BREAK;
        status = validate_fragment_syntax(request->syntax, *fragment, measurement,
                                          scope == NULL ? SIZE_MAX : scope->records);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (i == 0)
        {
            if (scope != NULL && measurement->syntax_records_inspected >= scope->records)
            {
                return LITRYN_ERROR_LIMIT;
            }
            status = litryn_edit_leaf_at(request->syntax, fragment->origin.start, &first_leaf,
                                         measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
    }
    if (scope != NULL && context->end - context->start > scope->bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    status = litryn_edit_allocate_counted(allocator, context->end - context->start, 1,
                                          (void **)&context->bytes, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_source_copy(request->source, request->expected_revision, context->start,
                                context->end - context->start, context->bytes);
    measurement->source_bytes_copied += context->end - context->start;
    measurement->context_bytes_inspected += context->end - context->start;
    if (status != LITRYN_OK)
    {
        return status;
    }
    {
        size_t entry = first_leaf;
        size_t owner = LITRYN_SYNTAX_NONE;
        while (entry != LITRYN_SYNTAX_NONE)
        {
            if (scope != NULL && measurement->syntax_records_inspected >= scope->records)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
            ++measurement->syntax_records_inspected;
            if (record->as.node.kind == LITRYN_SYNTAX_PARAGRAPH)
            {
                context->paragraph_start = litryn_edit_record_start(request->syntax, entry);
                context->paragraph_entry = entry;
                context->paragraph_found = true;
            }
            bool limited = false;
            const bool transparent = record->as.node.kind == LITRYN_SYNTAX_CONTENT &&
                                     litryn_edit_presentation_content(
                                         request, entry, measurement,
                                         scope == NULL ? SIZE_MAX : scope->records, &limited);
            if (limited)
            {
                return LITRYN_ERROR_LIMIT;
            }
            if ((record->as.node.kind == LITRYN_SYNTAX_CONTENT && !transparent) ||
                record->as.node.kind == LITRYN_SYNTAX_SOURCE)
            {
                owner = entry;
                break;
            }
            if ((record->as.node.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
                return LITRYN_OK;
            }
            entry = litryn_syntax_parent_entry(request->syntax, entry);
        }
        if (!context->paragraph_found || owner == LITRYN_SYNTAX_NONE)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            return LITRYN_OK;
        }
        {
            if (scope != NULL && measurement->authored_records_inspected >= scope->records)
            {
                return LITRYN_ERROR_LIMIT;
            }
            if (scope == NULL)
            {
                status = root_content(request->result, &body, &body_origin);
            }
            else
            {
                body = scope->content;
                status = litryn_edit_node_whole(request->result, body, &body_origin);
            }
            ++measurement->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (body_origin.source_entry != 0 ||
                litryn_edit_record_start(request->syntax, owner) != body_origin.start ||
                litryn_syntax_record_at(request->syntax, owner)->as.node.length !=
                    body_origin.length)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                return LITRYN_OK;
            }
            context->body = body;
            context->body_origin = body_origin;
        }
    }
    return LITRYN_OK;
}

void litryn_edit_destroy_text_context(litryn_allocator allocator, litryn_edit_text_context *context)
{
    litryn_deallocate(allocator, context->bytes, context->end - context->start, 1);
    litryn_deallocate(allocator, context->fragments,
                      context->fragment_count * sizeof(*context->fragments),
                      alignof(litryn_authored_text_fragment));
    *context = (litryn_edit_text_context){0};
}

litryn_result litryn_authored_edit_validate_state(const litryn_source *source,
                                                  const litryn_syntax_tree *syntax,
                                                  const litryn_authored_result *result,
                                                  litryn_source_id source_id,
                                                  litryn_u64 expected_revision,
                                                  size_t expected_length)
{
    if (source == NULL || syntax == NULL || result == NULL || !litryn_source_id_is_valid(source_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (litryn_source_revision(source) != expected_revision ||
        litryn_syntax_tree_source_revision(syntax) != expected_revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (litryn_source_length(source) != expected_length ||
        litryn_syntax_tree_source_length(syntax) != expected_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_authored_result_validate_source(result, 0, source_id, source);
}

static litryn_result
paragraph_children(const litryn_authored_result *result,
                   const litryn_edit_paragraph_context *paragraph,
                   litryn_authored_handle selected_text, bool require_selected_text,
                   litryn_authored_handle *out_first, litryn_authored_kind *out_first_kind,
                   litryn_authored_handle *out_last, litryn_authored_kind *out_last_kind,
                   size_t *out_selected_index, litryn_authored_edit_measurement *measurement,
                   litryn_authored_edit_capability *capability)
{
    bool found = false;
    for (size_t i = 0; i < paragraph->info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_child(result, paragraph->handle, i, &child);
        ++measurement->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        status = litryn_authored_result_node(result, child, &info);
        ++measurement->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool style = false;
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(result, child, &construct);
            ++measurement->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_authored_core_form core = construct.core_form;
            style = litryn_authored_core_scope(core) || (paragraph->atoms && construct.complete);
        }
        if ((info.kind != LITRYN_AUTHORED_TEXT && info.kind != LITRYN_AUTHORED_EMPHASIS &&
             info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_STRIKE &&
             info.kind != LITRYN_AUTHORED_UNDERLINE && info.kind != LITRYN_AUTHORED_SUPERSCRIPT &&
             info.kind != LITRYN_AUTHORED_SUBSCRIPT && info.kind != LITRYN_AUTHORED_MATH &&
             !style) ||
            (info.flags &
             (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
              LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0 ||
            info.issue_count != 0)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
            return LITRYN_OK;
        }
        if (i == 0)
        {
            *out_first = child;
            *out_first_kind = info.kind;
        }
        if (i + 1 == paragraph->info.child_count)
        {
            *out_last = child;
            *out_last_kind = info.kind;
        }
        if (litryn_authored_handle_equal(child, selected_text))
        {
            found = true;
            *out_selected_index = i;
        }
    }
    if (require_selected_text && !found)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    }
    return LITRYN_OK;
}

static litryn_result add_measurement(size_t *field, size_t amount)
{
    return litryn_edit_add_size(*field, amount, field) ? LITRYN_OK : LITRYN_ERROR_OVERFLOW;
}

static litryn_result
include_profile_measurement(litryn_authored_edit_measurement *measurement,
                            litryn_authored_profile_measurement profile_measurement)
{
    if (add_measurement(&measurement->authored_records_inspected,
                        profile_measurement.authored_records_inspected) != LITRYN_OK ||
        add_measurement(&measurement->syntax_records_inspected,
                        profile_measurement.syntax_records_inspected) != LITRYN_OK ||
        add_measurement(&measurement->context_bytes_inspected,
                        profile_measurement.source_bytes_inspected) != LITRYN_OK ||
        add_measurement(&measurement->source_bytes_copied,
                        profile_measurement.source_bytes_inspected) != LITRYN_OK ||
        add_measurement(&measurement->allocation_calls, profile_measurement.allocation_calls) !=
            LITRYN_OK ||
        add_measurement(&measurement->allocated_bytes, profile_measurement.allocated_bytes) !=
            LITRYN_OK ||
        add_measurement(&measurement->profile_contexts_inspected,
                        profile_measurement.contexts_created) != LITRYN_OK ||
        add_measurement(&measurement->profile_events_inspected,
                        profile_measurement.events_created) != LITRYN_OK ||
        add_measurement(&measurement->profile_allocation_calls,
                        profile_measurement.allocation_calls) != LITRYN_OK ||
        add_measurement(&measurement->profile_allocated_bytes,
                        profile_measurement.allocated_bytes) != LITRYN_OK)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_include_edit_measurement(litryn_authored_edit_measurement *measurement,
                                                   litryn_authored_edit_measurement included)
{
    if (add_measurement(&measurement->text_fragments_inspected,
                        included.text_fragments_inspected) != LITRYN_OK ||
        add_measurement(&measurement->authored_records_inspected,
                        included.authored_records_inspected) != LITRYN_OK ||
        add_measurement(&measurement->context_bytes_inspected, included.context_bytes_inspected) !=
            LITRYN_OK ||
        add_measurement(&measurement->syntax_records_inspected,
                        included.syntax_records_inspected) != LITRYN_OK ||
        add_measurement(&measurement->replacement_bytes_inspected,
                        included.replacement_bytes_inspected) != LITRYN_OK ||
        add_measurement(&measurement->result_boundary_bytes_inspected,
                        included.result_boundary_bytes_inspected) != LITRYN_OK ||
        add_measurement(&measurement->result_boundary_fragments_inspected,
                        included.result_boundary_fragments_inspected) != LITRYN_OK ||
        add_measurement(&measurement->source_bytes_copied, included.source_bytes_copied) !=
            LITRYN_OK ||
        add_measurement(&measurement->emitted_edit_count, included.emitted_edit_count) !=
            LITRYN_OK ||
        add_measurement(&measurement->emitted_insert_bytes, included.emitted_insert_bytes) !=
            LITRYN_OK ||
        add_measurement(&measurement->allocation_calls, included.allocation_calls) != LITRYN_OK ||
        add_measurement(&measurement->allocated_bytes, included.allocated_bytes) != LITRYN_OK ||
        add_measurement(&measurement->formatting_body_owners, included.formatting_body_owners) !=
            LITRYN_OK ||
        add_measurement(&measurement->formatting_paragraphs, included.formatting_paragraphs) !=
            LITRYN_OK ||
        add_measurement(&measurement->profile_contexts_inspected,
                        included.profile_contexts_inspected) != LITRYN_OK ||
        add_measurement(&measurement->profile_events_inspected,
                        included.profile_events_inspected) != LITRYN_OK ||
        add_measurement(&measurement->profile_allocation_calls,
                        included.profile_allocation_calls) != LITRYN_OK ||
        add_measurement(&measurement->profile_allocated_bytes, included.profile_allocated_bytes) !=
            LITRYN_OK)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (included.document_old_owners != 0)
    {
        if (measurement->document_old_owners != 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        measurement->document_first_owner = included.document_first_owner;
        measurement->document_old_owners = included.document_old_owners;
        measurement->document_new_owners = included.document_new_owners;
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_project_edit_content(
    const litryn_authored_content_scope *scope, litryn_allocator allocator,
    const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *result, litryn_source_id source_id, litryn_u64 expected_revision,
    size_t expected_length, litryn_authored_handle root, litryn_authored_handle selected_text,
    litryn_authored_profile_projection **out_projection, litryn_authored_profile_block *out_block,
    litryn_authored_profile_context *out_context, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability)
{
    const litryn_authored_profile_request request = {
        .source = source,
        .syntax = syntax,
        .result = result,
        .source_id = source_id,
        .expected_revision = expected_revision,
        .expected_length = expected_length,
        .root = root,
        .windowed = scope && scope->windowed,
        .bounded = scope && scope->bounded,
        .window_start = scope ? scope->window_start : 0,
        .window_end = scope ? scope->window_end : 0,
        .realized = scope ? scope->realized : (litryn_authored_realized){0},
    };
    litryn_authored_profile_projection *projection = NULL;
    litryn_result status = litryn_authored_profile_project_content(
        allocator, scope ? scope->content : litryn_authored_handle_null(), &request, &projection);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_profile_measurement profile_measurement =
        litryn_authored_profile_projection_measurement(projection);
    status = include_profile_measurement(measurement, profile_measurement);
    if (status != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return status;
    }
    if (litryn_authored_profile_projection_disposition(projection) !=
            LITRYN_AUTHORED_PROFILE_VALID ||
        (litryn_authored_profile_projection_block_count(projection) != 1 &&
         !litryn_authored_handle_is_valid(selected_text)))
    {
        litryn_authored_profile_projection_destroy(projection);
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
        return LITRYN_OK;
    }
    size_t selected_block = 0;
    if (litryn_authored_profile_projection_block_count(projection) != 1)
    {
        selected_block = SIZE_MAX;
        for (size_t i = 0; i < litryn_authored_profile_projection_block_count(projection); ++i)
        {
            litryn_authored_profile_block block;
            status = litryn_authored_profile_projection_block(projection, i, &block);
            if (status != LITRYN_OK)
            {
                break;
            }
            for (size_t j = 0; j < block.event_count; ++j)
            {
                litryn_authored_profile_event event;
                status = litryn_authored_profile_projection_event(projection, block.first_event + j,
                                                                  &event);
                ++measurement->profile_events_inspected;
                if (status != LITRYN_OK)
                {
                    break;
                }
                if (event.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT &&
                    litryn_authored_handle_equal(event.owner, selected_text))
                {
                    selected_block = i;
                    break;
                }
            }
            if (status != LITRYN_OK || selected_block != SIZE_MAX)
            {
                break;
            }
        }
        if (status != LITRYN_OK || selected_block == SIZE_MAX)
        {
            litryn_authored_profile_projection_destroy(projection);
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            return status;
        }
    }
    status = litryn_authored_profile_projection_block(projection, selected_block, out_block);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_profile_projection_context(projection, out_block->root_context,
                                                            out_context);
    }
    if (status != LITRYN_OK || !litryn_authored_handle_equal(out_block->owner, root) ||
        !litryn_authored_handle_equal(out_context->owner, root))
    {
        litryn_authored_profile_projection_destroy(projection);
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    if (add_measurement(&measurement->profile_contexts_inspected, 1) != LITRYN_OK)
    {
        litryn_authored_profile_projection_destroy(projection);
        return LITRYN_ERROR_OVERFLOW;
    }
    *out_projection = projection;
    return LITRYN_OK;
}

litryn_result litryn_edit_comment_opening(const litryn_syntax_tree *syntax, size_t at, size_t *end,
                                          litryn_authored_edit_measurement *measurement)
{
    *end = 0;
    size_t leaf;
    if (at >= syntax->source_length)
    {
        return LITRYN_OK;
    }
    litryn_result status = litryn_edit_leaf_at(syntax, at, &leaf, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(syntax, leaf);
    const size_t start = litryn_edit_record_start(syntax, leaf);
    if (record->as.node.kind == LITRYN_SYNTAX_COMMENT && start == at)
    {
        *end = start + record->as.node.length;
        /* A comment line of text, not one in a command's argument list: that one stays the
         * command's (`SIZE_MAX`). */
        for (size_t owner = litryn_syntax_parent_entry(syntax, leaf); owner != LITRYN_SYNTAX_NONE;
             owner = litryn_syntax_parent_entry(syntax, owner))
        {
            const litryn_syntax_record *parent = litryn_syntax_record_at(syntax, owner);
            ++measurement->syntax_records_inspected;
            if (parent == NULL || parent->type != LITRYN_SYNTAX_RECORD_NODE ||
                parent->as.node.kind == LITRYN_SYNTAX_ARGUMENTS)
            {
                *end = SIZE_MAX;
                break;
            }
            if (owner == 0)
            {
                break;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_whitespace_source_range(const litryn_source *source, litryn_u64 revision,
                                                  size_t start, size_t end, bool allow_initial_bom,
                                                  bool *out_whitespace, bool *out_newline,
                                                  litryn_authored_edit_measurement *measurement)
{
    unsigned char bytes[128];
    static const unsigned char bom[] = {0xefu, 0xbbu, 0xbfu};
    size_t position = start;
    bool whitespace = true, newline = false;
    if (end < start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    while (whitespace && position < end)
    {
        const size_t count = end - position < sizeof(bytes) ? end - position : sizeof(bytes);
        litryn_result status = litryn_source_copy(source, revision, position, count, bytes);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (add_measurement(&measurement->source_bytes_copied, count) != LITRYN_OK ||
            add_measurement(&measurement->context_bytes_inspected, count) != LITRYN_OK)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        for (size_t i = 0; i < count; ++i)
        {
            const size_t absolute = position + i;
            if (allow_initial_bom && absolute < sizeof(bom) && bytes[i] == bom[absolute])
            {
                continue;
            }
            if (bytes[i] != ' ' && bytes[i] != '\t' && bytes[i] != '\r' && bytes[i] != '\n')
            {
                whitespace = false;
            }
            newline = newline || bytes[i] == '\r' || bytes[i] == '\n';
        }
        position += count;
    }
    *out_whitespace = whitespace;
    *out_newline = newline;
    return LITRYN_OK;
}

litryn_result litryn_edit_profile_root_syntax_entry(const litryn_syntax_tree *syntax,
                                                    const litryn_authored_profile_block *block,
                                                    const litryn_authored_profile_context *context,
                                                    litryn_authored_origin body_origin,
                                                    size_t *out_entry, size_t *out_owner,
                                                    litryn_authored_edit_measurement *measurement)
{
    if (!context->has_whole_origin || context->whole_origin.source_entry != 0 ||
        context->whole_origin.length == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t entry;
    litryn_result status =
        litryn_edit_leaf_at(syntax, context->whole_origin.start, &entry, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_syntax_kind wanted = block->kind == LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH
                                          ? LITRYN_SYNTAX_PARAGRAPH
                                          : LITRYN_SYNTAX_CONSTRUCT;
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++measurement->syntax_records_inspected;
        if (record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == wanted &&
            litryn_edit_record_start(syntax, entry) == context->whole_origin.start &&
            record->as.node.length == context->whole_origin.length)
        {
            break;
        }
        entry = litryn_syntax_parent_entry(syntax, entry);
    }
    if (entry == LITRYN_SYNTAX_NONE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (block->kind == LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE)
    {
        entry = litryn_syntax_parent_entry(syntax, entry);
        const litryn_syntax_record *wrapper = litryn_syntax_record_at(syntax, entry);
        ++measurement->syntax_records_inspected;
        if (entry == LITRYN_SYNTAX_NONE || wrapper == NULL ||
            wrapper->type != LITRYN_SYNTAX_RECORD_NODE ||
            wrapper->as.node.kind != LITRYN_SYNTAX_STANDALONE_CONSTRUCT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    const size_t owner = litryn_syntax_parent_entry(syntax, entry);
    const litryn_syntax_record *owner_record = litryn_syntax_record_at(syntax, owner);
    ++measurement->syntax_records_inspected;
    if (owner == LITRYN_SYNTAX_NONE || owner_record == NULL ||
        owner_record->type != LITRYN_SYNTAX_RECORD_NODE ||
        (owner_record->as.node.kind != LITRYN_SYNTAX_SOURCE &&
         owner_record->as.node.kind != LITRYN_SYNTAX_CONTENT) ||
        body_origin.source_entry != 0 ||
        litryn_edit_record_start(syntax, owner) != body_origin.start ||
        owner_record->as.node.length != body_origin.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_entry = entry;
    *out_owner = owner;
    return LITRYN_OK;
}

/* Binary search of current child origins; only the immediate neighbors are
 * admitted. Neither display order nor a scan through litryn_edit_unsupported owners is used. */
litryn_result litryn_edit_position_slot(const litryn_authored_text_edit_request *request,
                                        litryn_authored_paragraph_gap *gap, size_t position,
                                        litryn_authored_edit_measurement *measurement)
{
    size_t low = 0;
    size_t high = gap->slot_count - 1;
    while (low < high)
    {
        size_t middle = low + (high - low) / 2;
        litryn_authored_handle child;
        litryn_authored_origin origin;
        litryn_result status =
            litryn_authored_result_child(request->result, gap->body, middle, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(request->result, child, &origin);
        }
        ++measurement->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.start < position)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    gap->slot = low;
    return LITRYN_OK;
}

/* Read the anchor once for the inline range and vacant position planners.
 * These are the placements that can stand on separate lines (LANGUAGE §5). */
litryn_result litryn_edit_anchor_placement(const litryn_authored_text_edit_request *r,
                                           litryn_authored_handle node, size_t entries,
                                           litryn_edit_anchor *out,
                                           litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    *out = LITRYN_EDIT_IN_LINE;
    for (size_t e = 0; status == LITRYN_OK && *out == LITRYN_EDIT_IN_LINE && e < entries; ++e)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info binding;
        status = litryn_authored_result_entry(r->result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        status = litryn_authored_result_node(r->result, entry.target, &binding);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || binding.kind != LITRYN_AUTHORED_BINDING ||
            binding.entry_count != 1)
        {
            continue;
        }
        litryn_authored_name name;
        size_t segments = 0;
        litryn_authored_origin spelled;
        status = litryn_authored_result_name(r->result, entry.target, &name);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_name_segment_count(r->result, name, &segments);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || segments != 1)
        {
            continue;
        }
        status = litryn_authored_result_name_segment(r->result, name, 0, &spelled);
        ++work->authored_records_inspected;
        char word[7] = {0};
        if (status != LITRYN_OK || spelled.length != 6)
        {
            continue;
        }
        status =
            litryn_authored_result_copy_origin(r->result, &spelled, r->source_id, r->source, word);
        work->context_bytes_inspected += 6;
        if (status != LITRYN_OK || memcmp(word, "anchor", 6))
        {
            continue;
        }
        litryn_authored_entry value;
        status = litryn_authored_result_entry(r->result, entry.target, 0, &value);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, value.target, &spelled);
            ++work->authored_records_inspected;
        }
        /* On its own lines: above, at its column's top or bottom, in a margin or free
         * (LANGUAGE §5). */
        if (status != LITRYN_OK || spelled.length < 3 || spelled.length > sizeof(word))
        {
            continue;
        }
        status =
            litryn_authored_result_copy_origin(r->result, &spelled, r->source_id, r->source, word);
        work->context_bytes_inspected += spelled.length;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (spelled.length == 4 && !memcmp(word, "free", 4))
        {
            *out = LITRYN_EDIT_FREE;
        }
        else if ((spelled.length == 7 && !memcmp(word, "outside", 7)) ||
                 (spelled.length == 6 && !memcmp(word, "inside", 6)))
        {
            *out = LITRYN_EDIT_MARGIN;
        }
        else if ((spelled.length == 5 && !memcmp(word, "above", 5)) ||
                 (spelled.length == 3 && !memcmp(word, "top", 3)) ||
                 (spelled.length == 6 && !memcmp(word, "bottom", 6)))
        {
            *out = LITRYN_EDIT_APART;
        }
    }
    return status;
}

static litryn_result position_child_info(const litryn_authored_result *result,
                                         litryn_authored_handle parent, size_t index,
                                         litryn_authored_handle *out,
                                         litryn_authored_node_info *info,
                                         litryn_authored_edit_measurement *work)
{
    litryn_result status = litryn_authored_result_child(result, parent, index, out);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(result, *out, info);
        ++work->authored_records_inspected;
    }
    return status;
}

litryn_result litryn_edit_blank_to_edge(const litryn_authored_text_edit_request *request, size_t at,
                                        size_t bound, bool *out,
                                        litryn_authored_edit_measurement *measurement)
{
    const bool back = bound < at;
    *out = true;
    while (*out && at != bound)
    {
        char byte;
        const litryn_result status = litryn_source_copy(request->source, request->expected_revision,
                                                        back ? at - 1 : at, 1, &byte);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++measurement->source_bytes_copied;
        ++measurement->context_bytes_inspected;
        *out = byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
        at = back ? at - 1 : at + 1;
    }
    return LITRYN_OK;
}

/* Whether `call` is an object that takes no room in the text it is written in: one standing free
 * (`anchor: free`) or, where `notes`, a margin note (`anchor: outside` or `inside`). */
static litryn_result stands_free(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle call, const litryn_authored_node_info *info,
                                 bool notes, bool *out, litryn_authored_edit_measurement *work)
{
    *out = false;
    if (info->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info->flags || info->issue_count)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    litryn_result status = litryn_authored_result_construct(r->result, call, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
         construct.core_form != LITRYN_AUTHORED_CORE_FIGURE))
    {
        return status;
    }
    litryn_edit_anchor place;
    status = litryn_edit_anchor_placement(r, call, info->entry_count, &place, work);
    *out = status == LITRYN_OK &&
           ((place == LITRYN_EDIT_MARGIN && notes) ||
            (place == LITRYN_EDIT_FREE && construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED));
    return status;
}

/* Moves *cursor past `child` where it is a free anchor (`notes` as stands_free takes it), or blank
 * text or a separator, with only blank bytes before it; *out false otherwise. */
static litryn_result free_anchor(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle child,
                                 const litryn_authored_node_info *info, bool notes, size_t *cursor,
                                 size_t end, bool *out, litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_origin origin;
    litryn_result status = litryn_edit_node_whole(r->result, child, &origin);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || origin.start > end || origin.length > end - origin.start)
    {
        return status;
    }
    if (origin.start + origin.length <= *cursor || info->flags || info->issue_count)
    {
        *out = origin.start + origin.length <= *cursor; /* Before it. */
        return LITRYN_OK;
    }
    if (info->kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return info->kind == LITRYN_AUTHORED_TEXT ||
                       info->kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR
                   ? litryn_edit_blank_to_edge(r, *cursor, origin.start + origin.length, out, work)
                   : LITRYN_OK;
    }
    bool stands = false;
    status = origin.start < *cursor ? LITRYN_OK : stands_free(r, child, info, notes, &stands, work);
    if (status != LITRYN_OK || !stands)
    {
        return status;
    }
    status = litryn_edit_blank_to_edge(r, *cursor, origin.start, out, work);
    *cursor = status == LITRYN_OK && *out ? origin.start + origin.length : *cursor;
    return status;
}

/* The first of `node`'s children starting at or after `at`, and how many it has. */
static litryn_result children_from(const litryn_authored_text_edit_request *r,
                                   litryn_authored_handle node, size_t at, size_t *first,
                                   size_t *count, litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_paragraph_gap gap = {.body = node, .slot_count = info.child_count + 1};
    status = litryn_edit_position_slot(r, &gap, at, work);
    *first = gap.slot;
    *count = info.child_count;
    return status;
}

static litryn_result free_run(const litryn_authored_text_edit_request *r,
                              litryn_authored_handle content, bool notes, size_t end,
                              size_t *cursor, litryn_authored_edit_measurement *work)
{
    size_t count = 0;
    size_t first = 0;
    litryn_result status = children_from(r, content, *cursor, &first, &count, work);
    bool passes = status == LITRYN_OK;
    /* The child before the first starting at the cursor may hold it. */
    for (size_t i = first - (first != 0); passes && i < count; ++i)
    {
        /* One alone on its line is the body's own, those on a line with others a paragraph's. */
        litryn_authored_handle own;
        litryn_authored_node_info info;
        size_t inner = 1;
        size_t within = 0;
        status = position_child_info(r->result, content, i, &own, &info, work);
        const bool line = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH;
        status = line ? children_from(r, own, *cursor, &within, &inner, work) : status;
        passes = status == LITRYN_OK;
        for (size_t j = within - (within != 0); passes && j < inner; ++j)
        {
            litryn_authored_handle child = own;
            status = line ? position_child_info(r->result, own, j, &child, &info, work) : status;
            status = status == LITRYN_OK
                         ? free_anchor(r, child, &info, notes, cursor, end, &passes, work)
                         : status;
            passes = passes && status == LITRYN_OK;
        }
    }
    return status;
}

litryn_result litryn_authored_free_run(const litryn_authored_text_edit_request *r,
                                       litryn_authored_handle content, size_t end, size_t *cursor,
                                       litryn_authored_edit_measurement *work)
{
    return free_run(r, content, true, end, cursor, work);
}

litryn_result litryn_authored_empty_story_caret(const litryn_authored_text_edit_request *r,
                                                litryn_authored_handle content, size_t end,
                                                size_t *cursor,
                                                litryn_authored_edit_measurement *work)
{
    return free_run(r, content, false, end, cursor, work);
}

/* The free anchors ending the first `count` children of `node`, each parted from what follows it by
 * a line ending where `lines`: *from moves back to the start of the first; *all when they are all
 * it holds there but spaces and line endings. */
static litryn_result free_back(const litryn_authored_text_edit_request *r,
                               litryn_authored_handle node, size_t count, bool lines, size_t *from,
                               bool *all, litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    *all = true;
    while (status == LITRYN_OK && *all && count-- > 0)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        status = position_child_info(r->result, node, count, &child, &info, work);
        status = status == LITRYN_OK ? litryn_edit_node_whole(r->result, child, &origin) : status;
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            /* Those on one line are a paragraph's, which may go on past there. */
            size_t first = *from;
            size_t before = 0;
            size_t unused = 0;
            status = children_from(r, child, first, &before, &unused, work);
            status = status == LITRYN_OK ? free_back(r, child, before, lines, &first, all, work)
                                         : status;
            *from = *all ? first : *from;
        }
        else if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_TEXT &&
                 origin.start + origin.length > *from)
        {
            status = litryn_edit_blank_to_edge(r, origin.start, *from, all, work);
        }
        else if (status == LITRYN_OK)
        {
            size_t cursor = origin.start;
            bool blank = true, parted = true;
            status = free_anchor(r, child, &info, true, &cursor, *from, all, work);
            if (status == LITRYN_OK && *all && cursor != origin.start)
            {
                status = litryn_edit_whitespace_source_range(
                    r->source, r->expected_revision, cursor, *from, false, &blank, &parted, work);
                *all = blank && (parted || !lines);
                *from = *all ? origin.start : *from;
            }
        }
    }
    return status;
}

litryn_result litryn_authored_free_before(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle content, size_t at, bool lines,
                                          size_t *from, litryn_authored_edit_measurement *work)
{
    *from = at;
    size_t before = 0;
    size_t unused = 0;
    bool all;
    const litryn_result status = children_from(r, content, at, &before, &unused, work);
    return status == LITRYN_OK ? free_back(r, content, before, lines, from, &all, work) : status;
}

litryn_result litryn_edit_position_child(const litryn_authored_text_edit_request *request,
                                         litryn_authored_handle body, size_t index,
                                         litryn_authored_handle *child,
                                         litryn_authored_origin *origin, bool *marker,
                                         litryn_authored_edit_capability *capability,
                                         litryn_authored_edit_measurement *measurement)
{
    /* Staged value outputs are inert even on failure. Callers still require
     * both successful status and capability before using current owner facts. */
    *child = litryn_authored_handle_null();
    *origin = (litryn_authored_origin){0};
    *marker = false;
    litryn_result status = litryn_authored_result_child(request->result, body, index, child);
    litryn_authored_node_info info;
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(request->result, *child, &info);
    }
    ++measurement->authored_records_inspected;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(request->result, *child, origin);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (origin->source_entry != 0 || origin->start > request->expected_length ||
        origin->length > request->expected_length - origin->start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool block = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(request->result, *child, &construct);
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* An empty paragraph's marker, or a \\break between paragraphs (LANGUAGE "\\break"),
         * which Backspace after it removes as it does the marker. */
        *marker = (construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE && info.child_count == 0 &&
                   info.entry_count == 0) ||
                  (construct.core_form == LITRYN_AUTHORED_CORE_BREAK && info.child_count == 0);
        /* A complete construct standing apart (litryn_authored_block_neighbour) stands as a
         * paragraph does: new text beside it is set apart by a blank line, and its own text keeps
         * its own rules. The file's root holds declarations, which only the gap's own reading
         * admits (position_gap_child). */
        const litryn_authored_core_form core = construct.core_form;
        litryn_authored_handle root;
        status = litryn_authored_result_root_content(request->result, &root);
        if (status != LITRYN_OK)
        {
            return status;
        }
        block = construct.complete && !litryn_authored_handle_equal(root, body) &&
                litryn_authored_block_neighbour(core, LITRYN_AUTHORED_STANDS_APART);
    }
    if (block && info.issue_count == 0 &&
        (info.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE)) == 0)
    {
        return LITRYN_OK;
    }
    if (info.issue_count != 0 ||
        (info.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE)) != 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROBLEM;
    }
    else if (info.kind != LITRYN_AUTHORED_PARAGRAPH && !*marker)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    if (*capability == LITRYN_AUTHORED_EDIT_CAPABLE && info.kind == LITRYN_AUTHORED_PARAGRAPH)
    {
        /* A neighbouring paragraph stays whole beside the position, its complete calls (a field,
         * an object, a `\\verb`, a declared command's call) with it; one holding a form not read
         * whole (an unfinished call, a stray group) refuses. */
        const litryn_edit_paragraph_context paragraph = {
            .handle = *child, .info = info, .atoms = true};
        litryn_authored_handle first = {0};
        litryn_authored_handle last = {0};
        litryn_authored_kind first_kind;
        litryn_authored_kind last_kind;
        size_t selected = 0;
        status = paragraph_children(request->result, &paragraph, litryn_authored_handle_null(),
                                    false, &first, &first_kind, &last, &last_kind, &selected,
                                    measurement, capability);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (*capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            *capability = (info.flags & LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES) != 0
                              ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROBLEM
                              : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    return LITRYN_OK;
}

static litryn_result content_owner(const litryn_authored_result *result,
                                   const litryn_authored_content_scope *scope,
                                   litryn_authored_handle *body, litryn_authored_origin *origin)
{
    if (!scope)
    {
        return root_content(result, body, origin);
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, scope->content, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONTENT || !scope->records ||
        !scope->bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *body = scope->content;
    return litryn_edit_node_whole(result, *body, origin);
}

/* Delimiters come from current authored/CST origins, never guessed raw bytes.
 * Supplied BODY excludes both braces. An exact entry root has no delimiters;
 * its independently checked owner/profile interval remains planning authority. */
litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *r,
                                           litryn_authored_content_scope scope, size_t *start,
                                           size_t *end, litryn_authored_edit_measurement *work,
                                           litryn_authored_edit_capability *capability)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, scope.content, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A problem in another paragraph of the body (a brace missing there) leaves an empty line its
     * own: the body stands where both its delimiters do, proved below. Any other edit may reach the
     * problem. */
    const litryn_u32 problems = r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE
                                    ? LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_HAS_ISSUES
                                    : ~UINT32_C(0);
    if ((info.flags & problems) || info.issue_count)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    litryn_authored_handle root;
    litryn_authored_origin root_origin;
    status = root_content(r->result, &root, &root_origin);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_authored_handle_equal(root, scope.content))
    {
        /* This envelope alone grants no operation. Scoped acquisition still
         * proves supported children, both endpoints and every interior owner;
         * config, Lua, generic calls and hidden trivia remain barriers. Native
         * text admission is story-owned, so only lower-level callers reach this. */
        if (root_origin.source_entry || root_origin.start > r->expected_length ||
            root_origin.length > r->expected_length - root_origin.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (work->authored_records_inspected >= scope.records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++work->authored_records_inspected;
        *start = root_origin.start;
        *end = root_origin.start + root_origin.length;
        return LITRYN_OK;
    }
    litryn_authored_origin open = {0};
    litryn_authored_origin close = {0};
    litryn_authored_origin body = {0};
    size_t found = 0;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        if (work->authored_records_inspected >= scope.records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++work->authored_records_inspected;
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(r->result, scope.content, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.source_entry || origin.start > r->expected_length ||
            origin.length > r->expected_length - origin.start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER)
        {
            open = origin;
            ++found;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER)
        {
            close = origin;
            ++found;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            body = origin;
            ++found;
        }
    }
    if (found != 3 || !open.length || !close.length || open.start + open.length != body.start ||
        body.start + body.length != close.start)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    *start = body.start;
    *end = close.start;
    return LITRYN_OK;
}

litryn_result litryn_edit_request_body(const litryn_authored_text_edit_request *request,
                                       litryn_authored_handle *body, litryn_authored_origin *origin,
                                       size_t *start, size_t *end,
                                       litryn_authored_edit_capability *capability,
                                       litryn_authored_edit_measurement *work)
{
    if (request->content_scope)
    {
        litryn_result status = litryn_edit_content_interior(request, *request->content_scope, start,
                                                            end, work, capability);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        return content_owner(request->result, request->content_scope, body, origin);
    }
    const litryn_result status = root_content(request->result, body, origin);
    if (status == LITRYN_OK)
    {
        *start = 0;
        *end = request->expected_length;
        *capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        work->authored_records_inspected += 2;
    }
    return status;
}
