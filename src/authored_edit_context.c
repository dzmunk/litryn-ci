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

static litryn_result deletion_body(const litryn_authored_paragraph_text_request *request,
                                   litryn_authored_handle *out_body,
                                   litryn_authored_origin *out_origin, size_t *out_start,
                                   size_t *out_end, litryn_authored_edit_capability *capability,
                                   litryn_authored_edit_measurement *measurement);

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

bool litryn_edit_syntax_node_clean(const litryn_syntax_tree *syntax, size_t entry,
                                   litryn_authored_edit_measurement *measurement)
{
    const litryn_syntax_record *node = litryn_syntax_record_at(syntax, entry);
    if (node == NULL || node->type != LITRYN_SYNTAX_RECORD_NODE ||
        (node->as.node.flags & LITRYN_SYNTAX_FLAG_ERROR) != 0)
    {
        return false;
    }
    ++measurement->syntax_records_inspected;
    for (size_t i = 1; i <= node->as.node.metadata; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry + i);
        ++measurement->syntax_records_inspected;
        if (record == NULL || record->type == LITRYN_SYNTAX_RECORD_DIAGNOSTIC)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_edit_find_scoped_paragraph_context(
    const litryn_syntax_tree *syntax, const litryn_authored_result *result,
    litryn_authored_handle paragraph, const litryn_authored_content_scope *scope,
    litryn_edit_paragraph_context *context, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability)
{
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    size_t entry;
    litryn_result status = litryn_authored_result_node(result, paragraph, &context->info);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (context->info.kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        return LITRYN_OK;
    }
    if ((context->info.flags &
         (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
          LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0 ||
        context->info.issue_count != 0 || context->info.child_count == 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
        return LITRYN_OK;
    }
    status = litryn_edit_node_whole(result, paragraph, &context->origin);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (context->origin.source_entry != 0 || context->origin.length == 0 ||
        context->origin.start > syntax->source_length ||
        context->origin.length > syntax->source_length - context->origin.start)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        return LITRYN_OK;
    }
    status = litryn_edit_leaf_at(syntax, context->origin.start, &entry, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++measurement->syntax_records_inspected;
        if (record != NULL && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == LITRYN_SYNTAX_PARAGRAPH &&
            litryn_edit_record_start(syntax, entry) == context->origin.start &&
            record->as.node.length == context->origin.length)
        {
            break;
        }
        entry = litryn_syntax_parent_entry(syntax, entry);
    }
    if (entry == LITRYN_SYNTAX_NONE || !litryn_edit_syntax_node_clean(syntax, entry, measurement))
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        return LITRYN_OK;
    }
    context->syntax_entry = entry;
    context->owner_entry = litryn_syntax_parent_entry(syntax, entry);
    if (context->owner_entry == LITRYN_SYNTAX_NONE)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    const litryn_syntax_record *owner = litryn_syntax_record_at(syntax, context->owner_entry);
    ++measurement->syntax_records_inspected;
    status = litryn_edit_content_owner(result, scope, &body, &body_origin);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (owner == NULL || owner->type != LITRYN_SYNTAX_RECORD_NODE ||
        (owner->as.node.kind != LITRYN_SYNTAX_SOURCE &&
         owner->as.node.kind != LITRYN_SYNTAX_CONTENT) ||
        body_origin.source_entry != 0 ||
        litryn_edit_record_start(syntax, context->owner_entry) != body_origin.start ||
        owner->as.node.length != body_origin.length)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    if (scope)
    {
        litryn_authored_node_info body_info;
        status = litryn_authored_result_node(result, body, &body_info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool found = false;
        size_t low = 0;
        size_t high = body_info.child_count;
        while (low < high)
        {
            if (measurement->authored_records_inspected > scope->records ||
                scope->records - measurement->authored_records_inspected < 2)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const size_t mid = low + (high - low) / 2;
            litryn_authored_handle child;
            litryn_authored_origin origin;
            status = litryn_authored_result_child(result, body, mid, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_node_whole(result, child, &origin);
            }
            measurement->authored_records_inspected += 2;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.start < context->origin.start)
            {
                low = mid + 1;
            }
            else
            {
                high = mid;
            }
        }
        if (low < body_info.child_count)
        {
            if (measurement->authored_records_inspected >= scope->records)
            {
                return LITRYN_ERROR_LIMIT;
            }
            litryn_authored_handle child;
            status = litryn_authored_result_child(result, body, low, &child);
            ++measurement->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            found = litryn_authored_handle_equal(child, paragraph);
        }
        if (!found)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            return LITRYN_OK;
        }
    }
    context->handle = paragraph;
    return LITRYN_OK;
}

litryn_result litryn_edit_paragraph_children(
    const litryn_authored_result *result, const litryn_edit_paragraph_context *paragraph,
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

/* Whether the piece at `event` holds the Text or construct `text`: a \\verb its literal text. */
static litryn_result piece_holds(const litryn_authored_result *result,
                                 const litryn_authored_profile_projection *projection, size_t event,
                                 litryn_authored_handle text, litryn_authored_profile_piece *piece,
                                 bool *holds)
{
    litryn_authored_origin origin = {0};
    litryn_result status = litryn_authored_profile_projection_piece(projection, event, piece);
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(text))
    {
        status = litryn_edit_node_whole(result, text, &origin);
    }
    *holds = status == LITRYN_OK && litryn_authored_handle_is_valid(text) && !origin.source_entry &&
             origin.start >= piece->start && origin.start + origin.length <= piece->end;
    return status;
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
        .pieces = scope && scope->windowed && scope->pieces,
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
                bool holds = event.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT &&
                             litryn_authored_handle_equal(event.owner, selected_text);
                if (event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
                {
                    litryn_authored_profile_piece piece;
                    status = piece_holds(result, projection, block.first_event + j, selected_text,
                                         &piece, &holds);
                }
                if (status == LITRYN_OK && holds)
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

/* Rebind only leaf facts in an already validated, operation-local projection. */
litryn_result litryn_edit_formatted_projection_text(const litryn_authored_result *result,
                                                    litryn_authored_formatted_text *context,
                                                    litryn_authored_handle text,
                                                    litryn_authored_edit_capability *out_capability,
                                                    litryn_authored_edit_measurement *work)
{
    litryn_result status;
    context->context = SIZE_MAX;
    context->text = (litryn_authored_origin){0};
    context->leaf_visible = false;
    bool visible = false;
    for (size_t i = 0; i < context->block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        status = litryn_authored_profile_projection_event(context->projection,
                                                          context->block.first_event + i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            litryn_authored_profile_piece piece;
            bool holds;
            status = piece_holds(result, context->projection, context->block.first_event + i, text,
                                 &piece, &holds);
            if (status != LITRYN_OK)
            {
                return status;
            }
            context->visible_start = visible ? context->visible_start : piece.start;
            context->visible_start_text = visible ? context->visible_start_text : event.owner;
            context->visible_end = piece.end;
            context->visible_end_text = event.owner;
            visible = true;
            if (holds)
            {
                context->context = event.context;
                context->text = (litryn_authored_origin){.start = piece.start,
                                                         .length = piece.end - piece.start};
                context->leaf_start = piece.start;
                context->leaf_end = piece.end;
                context->leaf_visible = true;
            }
            continue;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(
            context->projection, context->block.first_event + i, &fragment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool selected = litryn_authored_handle_equal(event.owner, text);
        if (selected)
        {
            if (context->context == SIZE_MAX)
            {
                context->context = event.context;
                context->text = fragment.origin;
            }
            context->text.length =
                fragment.origin.start + fragment.origin.length - context->text.start;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        size_t start = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
        size_t end = fragment.origin.start + fragment.origin.length - event.suppressed_suffix +
                     (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
        if (!visible)
        {
            context->visible_start = start;
            context->visible_start_text = event.owner;
        }
        context->visible_end = end;
        context->visible_end_text = event.owner;
        visible = true;
        if (selected)
        {
            if (!context->leaf_visible)
            {
                context->leaf_start = start;
            }
            context->leaf_end = end;
            context->leaf_visible = true;
        }
    }
    const bool selected_text = litryn_authored_handle_is_valid(text);
    if (!visible || (selected_text && (!context->leaf_visible || context->context == SIZE_MAX)))
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        return LITRYN_OK;
    }
    if (selected_text && (context->leaf_start < context->text.start ||
                          context->leaf_end > context->text.start + context->text.length))
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    *out_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    return LITRYN_OK;
}

/* One current Paragraph projection supplies fixed-scope ancestry and whitespace
 * visibility to leaf operations. No context survives a plan. */
litryn_result litryn_authored_formatted_text_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    const litryn_authored_content_scope *scope, litryn_authored_formatted_text *out_context,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (scope == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_edit_scoped_formatted_text_query(allocator, request, scope, out_context,
                                                   out_capability, out_measurement);
}

litryn_result litryn_edit_scoped_formatted_text_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    const litryn_authored_content_scope *content_scope, litryn_authored_formatted_text *out_context,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_context == NULL ||
        out_capability == NULL || out_measurement == NULL ||
        (request->replacement_length != 0 && request->replacement == NULL))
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
    size_t selection_end;
    if (!litryn_edit_add_size(request->selection.start, request->selection.length, &selection_end))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_edit_paragraph_context paragraph = {0};
    litryn_authored_formatted_text context = {0};
    litryn_authored_profile_context root;
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    size_t body_start;
    size_t body_end;
    status = content_scope
                 ? litryn_edit_content_owner(request->result, content_scope, &body, &body_origin)
                 : deletion_body(request, &body, &body_origin, &body_start, &body_end, &capability,
                                 &work);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_find_scoped_paragraph_context(request->syntax, request->result,
                                                       request->paragraph, content_scope,
                                                       &paragraph, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* The paragraph's leaves from the selection's start to its end. */
    const litryn_syntax_record *syntax_paragraph =
        litryn_syntax_record_at(request->syntax, paragraph.syntax_entry);
    const size_t past_paragraph = paragraph.syntax_entry + syntax_paragraph->as.node.entries;
    size_t leaf = past_paragraph;
    if (request->selection.start < request->expected_length)
    {
        status = litryn_edit_leaf_at(request->syntax, request->selection.start, &leaf, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        leaf = leaf < paragraph.syntax_entry ? paragraph.syntax_entry : leaf;
    }
    for (size_t i = leaf; i < past_paragraph; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, i);
        ++work.syntax_records_inspected;
        if (record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            continue;
        }
        const size_t start = litryn_edit_record_start(request->syntax, i);
        if (start >= selection_end)
        {
            break;
        }
        if (record->as.node.kind == LITRYN_SYNTAX_COMMENT)
        {
            const size_t end = start + record->as.node.length;
            if (end > request->selection.start)
            {
                /* A comment goes only with text selected around its whole line. */
                litryn_edit_comment_cover cover;
                status = litryn_edit_comment_cover_of(request->source, request->expected_revision,
                                                      request->syntax, request->selection.start,
                                                      selection_end, false, &cover, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                if (cover != LITRYN_EDIT_COMMENTS_WHOLE)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                    goto done;
                }
                break;
            }
        }
    }
    status = litryn_edit_project_edit_content(
        content_scope, allocator, request->source, request->syntax, request->result,
        request->source_id, request->expected_revision, request->expected_length,
        request->paragraph, request->text, &context.projection, &context.block, &root, &work,
        &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    context.paragraph = paragraph.origin;
    context.context = SIZE_MAX;
    for (size_t i = 0; i < litryn_authored_profile_projection_context_count(context.projection);
         ++i)
    {
        litryn_authored_profile_context scope;
        status = litryn_authored_profile_projection_context(context.projection, i, &scope);
        ++work.profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT &&
            scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            goto done;
        }
    }
    status = litryn_edit_formatted_projection_text(request->result, &context, request->text,
                                                   &capability, &work);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET &&
        !litryn_authored_handle_is_valid(request->text) && content_scope && content_scope->windowed)
    {
        /* A windowed paragraph showing only inline objects (its atoms) and no text: its displayed
         * extent is theirs, with no Text at either end. */
        bool atoms = false;
        for (size_t i = 0; status == LITRYN_OK && i < context.block.event_count; ++i)
        {
            litryn_authored_profile_event event;
            litryn_authored_origin whole;
            status = litryn_authored_profile_projection_event(
                context.projection, context.block.first_event + i, &event);
            ++work.profile_events_inspected;
            if (status != LITRYN_OK || event.kind != LITRYN_AUTHORED_PROFILE_ATOM)
            {
                continue;
            }
            status = litryn_edit_node_whole(request->result, event.owner, &whole);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK || whole.source_entry || !whole.length)
            {
                continue;
            }
            if (!atoms)
            {
                context.visible_start = whole.start;
            }
            context.visible_end = whole.start + whole.length;
            atoms = true;
        }
        if (status == LITRYN_OK && atoms)
        {
            context.visible_start_text = context.visible_end_text = litryn_authored_handle_null();
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        }
    }
done:
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_authored_profile_projection_destroy(context.projection);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *out_context = context;
    }
    *out_capability = capability;
    *out_measurement = work;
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

litryn_result litryn_edit_comment_cover_of(const litryn_source *source, litryn_u64 revision,
                                           const litryn_syntax_tree *syntax, size_t start,
                                           size_t end, bool space_only,
                                           litryn_edit_comment_cover *out,
                                           litryn_authored_edit_measurement *measurement)
{
    *out = LITRYN_EDIT_COMMENTS_NONE;
    if (start >= end)
    {
        return LITRYN_OK;
    }
    /* A selection starting inside a comment's bytes holds part of it. */
    size_t leaf;
    litryn_result status = litryn_edit_leaf_at(syntax, start, &leaf, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_syntax_record_at(syntax, leaf)->as.node.kind == LITRYN_SYNTAX_COMMENT &&
        litryn_edit_record_start(syntax, leaf) != start)
    {
        *out = LITRYN_EDIT_COMMENTS_PARTIAL;
        return LITRYN_OK;
    }
    bool comments = false, text = false;
    /* Whether a selected line ending, then only horizontal whitespace, stands before `at`. */
    bool prefix = false;
    for (size_t at = start; at < end;)
    {
        unsigned char byte;
        status = litryn_edit_source_byte(source, revision, at, &byte, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\r' || byte == '\n')
        {
            prefix = true;
            ++at;
            continue;
        }
        if (byte == ' ' || byte == '\t')
        {
            ++at;
            continue;
        }
        size_t comment_end = 0;
        if (byte == '-')
        {
            status = litryn_edit_comment_opening(syntax, at, &comment_end, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (comment_end == SIZE_MAX)
        {
            *out = LITRYN_EDIT_COMMENTS_PARTIAL;
            return LITRYN_OK;
        }
        if (comment_end == 0 && space_only)
        {
            return LITRYN_OK;
        }
        if (comment_end == 0)
        {
            text = true;
            prefix = false;
            ++at;
            continue;
        }
        /* A whole comment line: the line ending before it and after it are selected. */
        unsigned char after = 0;
        if (!prefix || comment_end >= end)
        {
            *out = LITRYN_EDIT_COMMENTS_PARTIAL;
            return LITRYN_OK;
        }
        status = litryn_edit_source_byte(source, revision, comment_end, &after, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (after != '\r' && after != '\n')
        {
            *out = LITRYN_EDIT_COMMENTS_PARTIAL;
            return LITRYN_OK;
        }
        if (after == '\r' && comment_end + 1 < litryn_source_length(source))
        {
            unsigned char next = 0;
            status = litryn_edit_source_byte(source, revision, comment_end + 1, &next, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (next == '\n' && comment_end + 1 >= end)
            {
                *out = LITRYN_EDIT_COMMENTS_PARTIAL; /* Half of its CRLF. */
                return LITRYN_OK;
            }
        }
        comments = true;
        prefix = false;
        at = comment_end;
    }
    *out = !comments ? LITRYN_EDIT_COMMENTS_NONE
                     : (text ? LITRYN_EDIT_COMMENTS_WHOLE : LITRYN_EDIT_COMMENTS_SPACE);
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

/* Validate a removable fixed header from its actual CST, retaining its byte extent.
 * Comment-bearing headers are preserved by refusing structural removal/duplication. */
static litryn_result litryn_edit_fixed_header_end(const litryn_source *source, litryn_u64 revision,
                                                  const litryn_syntax_tree *syntax, size_t entry,
                                                  size_t *out_end,
                                                  litryn_authored_edit_measurement *work,
                                                  litryn_authored_edit_capability *capability)
{
    const litryn_syntax_record *owner = litryn_syntax_record_at(syntax, entry);
    if (owner == NULL || owner->type != LITRYN_SYNTAX_RECORD_NODE || owner->as.node.flags != 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    const char *name = owner->as.node.kind == LITRYN_SYNTAX_STRONG        ? "\\strong"
                       : owner->as.node.kind == LITRYN_SYNTAX_EMPHASIS    ? "\\emph"
                       : owner->as.node.kind == LITRYN_SYNTAX_STRIKE      ? "\\strike"
                       : owner->as.node.kind == LITRYN_SYNTAX_UNDERLINE   ? "\\underline"
                       : owner->as.node.kind == LITRYN_SYNTAX_SUPERSCRIPT ? "^"
                       : owner->as.node.kind == LITRYN_SYNTAX_SUBSCRIPT   ? "_"
                                                                          : NULL;
    if (name == NULL)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    bool named = false;
    for (size_t i = entry + 1; i < entry + owner->as.node.entries; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, i);
        ++work->syntax_records_inspected;
        if (record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            continue;
        }
        if (record->as.node.kind == LITRYN_SYNTAX_COMMENT)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            return LITRYN_OK;
        }
        if (record->as.node.kind == LITRYN_SYNTAX_TOKEN && record->as.node.length != 0 &&
            litryn_syntax_parent_entry(syntax, i) == entry)
        {
            const size_t end = litryn_edit_record_start(syntax, i) + record->as.node.length;
            unsigned char bytes[sizeof("\\underline{")];
            const size_t length = record->as.node.length;
            if (length > sizeof(bytes))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            litryn_result status =
                litryn_source_copy(source, revision, end - length, length, bytes);
            work->source_bytes_copied += length;
            work->context_bytes_inspected += length;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!named && (length < strlen(name) || memcmp(bytes, name, strlen(name)) != 0))
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                return LITRYN_OK;
            }
            named = true;
            const unsigned char byte = bytes[length - 1];
            if (byte == '{')
            {
                *out_end = end;
                return LITRYN_OK;
            }
        }
    }
    *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    return LITRYN_OK;
}

/* Canonical spelling is used only for newly generated wrappers. Existing header
 * ranges come from their actual delimiters, including empty options and trivia. */
litryn_result litryn_edit_fixed_scope_header(const litryn_authored_paragraph_text_request *request,
                                             litryn_authored_profile_context scope,
                                             const unsigned char **opening, size_t *length,
                                             litryn_authored_edit_measurement *work,
                                             litryn_authored_edit_capability *capability)
{
    const char *spelling = scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG     ? "\\strong{"
                           : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS ? "\\emph{"
                           : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRIKE   ? "\\strike{"
                           : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE
                               ? "\\underline{"
                           : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT ? "^{"
                           : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT   ? "_{"
                                                                                       : NULL;
    if (spelling == NULL || !scope.has_whole_origin || !scope.has_open_origin ||
        !scope.has_close_origin)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    *opening = (const unsigned char *)spelling;
    *length = strlen(spelling);
    if (scope.close_origin.length != 1 ||
        scope.close_origin.start + 1 != scope.whole_origin.start + scope.whole_origin.length)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        return LITRYN_OK;
    }
    size_t entry;
    litryn_result status =
        litryn_edit_leaf_at(request->syntax, scope.whole_origin.start, &entry, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    entry = litryn_syntax_parent_entry(request->syntax, entry);
    size_t end = 0;
    status = litryn_edit_fixed_header_end(request->source, request->expected_revision,
                                          request->syntax, entry, &end, work, capability);
    if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        end != scope.open_origin.start + scope.open_origin.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return status;
}

litryn_result litryn_edit_span_scope_header(const litryn_authored_paragraph_text_request *request,
                                            litryn_authored_profile_context scope, bool *span,
                                            size_t *header_end, bool *link,
                                            litryn_authored_edit_measurement *work,
                                            litryn_authored_edit_capability *capability)
{
    *span = false;
    if (link)
    {
        *link = false;
    }
    if (scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
    {
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct;
    litryn_result status =
        litryn_authored_result_construct(request->result, scope.owner, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* A \\block or \\quote (BLOCK) holds paragraphs, and a heading, item, caption or cell is
     * its text's container: only \\format and its short forms are STYLE, and a \\link where the
     * caller admits it. */
    if (link && construct.core_form == LITRYN_AUTHORED_CORE_LINK)
    {
        *link = true;
    }
    else if (construct.core_form != LITRYN_AUTHORED_CORE_STYLE)
    {
        return LITRYN_OK;
    }
    *span = true;
    if (!scope.has_whole_origin || !scope.has_open_origin || !scope.has_close_origin ||
        scope.whole_origin.source_entry || scope.open_origin.source_entry ||
        scope.close_origin.source_entry || scope.open_origin.length != 1 ||
        scope.open_origin.start <= scope.whole_origin.start || scope.close_origin.length != 1 ||
        scope.close_origin.start + 1 != scope.whole_origin.start + scope.whole_origin.length)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        return LITRYN_OK;
    }
    unsigned char previous = 0;
    for (size_t at = scope.whole_origin.start; at <= scope.open_origin.start; ++at)
    {
        unsigned char byte;
        status =
            litryn_edit_source_byte(request->source, request->expected_revision, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\n' || byte == '\r' || (byte == '-' && previous == '-') ||
            (at == scope.open_origin.start && byte != '{'))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            return LITRYN_OK;
        }
        previous = byte;
    }
    *header_end = scope.open_origin.start + 1;
    return LITRYN_OK;
}

/* Resolve the source-backed root Content. Individual range planners separately
 * prove ownership and preserve non-rendering configuration boundaries. */
static litryn_result deletion_body(const litryn_authored_paragraph_text_request *request,
                                   litryn_authored_handle *out_body,
                                   litryn_authored_origin *out_origin, size_t *out_start,
                                   size_t *out_end, litryn_authored_edit_capability *capability,
                                   litryn_authored_edit_measurement *measurement)
{
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    size_t body_start = 0;
    size_t body_end = request->expected_length;
    litryn_result status = root_content(request->result, &body, &body_origin);
    if (status != LITRYN_OK)
    {
        return status;
    }

    *out_body = body;

    *out_origin = body_origin;
    *capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    measurement->authored_records_inspected += 2;
    *out_start = body_start;
    *out_end = body_end;
    return LITRYN_OK;
}

static litryn_result observe_separator(const litryn_authored_paragraph_text_request *request,
                                       const litryn_authored_profile_event *event,
                                       litryn_authored_text_fragment fragment,
                                       litryn_edit_visible_separator *separator,
                                       litryn_authored_edit_measurement *work)
{
    const size_t position = request->selection.start;
    size_t end;
    size_t extended_end;
    if (!litryn_edit_add_size(fragment.origin.start, fragment.origin.length, &end) ||
        !litryn_edit_add_size(end, event->ordinary_extension, &extended_end))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
        fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
    {
        if (position == fragment.origin.start || position == extended_end)
        {
            *separator = (litryn_edit_visible_separator){true, fragment.origin.start, extended_end};
        }
    }
    else if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        const size_t first = fragment.origin.start + event->suppressed_prefix;
        const size_t last = end - event->suppressed_suffix;
        /* Canonical literals contain isolated raw spaces. Only probe bytes at
         * this caret, or the supplier of a folded sequence ending at this caret. */
        for (size_t side = 0; side < 3; ++side)
        {
            size_t at = position;
            if (side == 1)
            {
                if (at == 0)
                {
                    continue;
                }
                --at;
            }
            if (side == 2)
            {
                if (event->ordinary_extension == 0 || position != extended_end)
                {
                    continue;
                }
                at = end - 1;
            }
            if (at < first || at >= last)
            {
                continue;
            }
            unsigned char byte;
            litryn_result status =
                litryn_source_copy(request->source, request->expected_revision, at, 1, &byte);
            ++work->source_bytes_copied;
            ++work->context_bytes_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (byte != ' ')
            {
                continue;
            }
            const size_t sequence_end = at + 1 == end ? extended_end : at + 1;
            if (position == at || position == sequence_end)
            {
                *separator = (litryn_edit_visible_separator){true, at, sequence_end};
                break;
            }
        }
    }
    return LITRYN_OK;
}

/* Current root-Content placement is independent of a Paragraph's Text topology. */
static litryn_result paragraph_body_edges(const litryn_authored_paragraph_text_request *request,
                                          litryn_authored_handle body, size_t body_start,
                                          size_t body_end, litryn_authored_origin whole,
                                          bool *out_first, bool *out_last,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *measurement)
{
    litryn_result status;
    litryn_authored_node_info info;
    litryn_authored_handle child;
    bool first, last;
    status = litryn_authored_result_node(request->result, body, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.child_count == 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        return status;
    }
    status = litryn_authored_result_child(request->result, body, 0, &child);
    if (status != LITRYN_OK)
    {
        return status;
    }
    first = litryn_authored_handle_equal(child, request->paragraph);
    status = litryn_authored_result_child(request->result, body, info.child_count - 1, &child);
    if (status != LITRYN_OK)
    {
        return status;
    }
    last = litryn_authored_handle_equal(child, request->paragraph);
    /* Child identity never skips declarations/comments. Exterior source trivia
     * must independently satisfy the existing gap predicate. */
    if (whole.source_entry != 0 || whole.start < body_start || whole.start > body_end ||
        whole.length > body_end - whole.start)
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    bool newline;
    if (first)
    {
        status = litryn_edit_whitespace_source_range(request->source, request->expected_revision,
                                                     body_start, whole.start, true, &first,
                                                     &newline, measurement);
    }
    if (status == LITRYN_OK && last)
    {
        status = litryn_edit_whitespace_source_range(request->source, request->expected_revision,
                                                     whole.start + whole.length, body_end, false,
                                                     &last, &newline, measurement);
    }
    if (status == LITRYN_OK)
    {
        *out_first = first;
        *out_last = last;
    }
    return status;
}

static litryn_result litryn_edit_project_edit_root(
    litryn_allocator allocator, const litryn_source *source, const litryn_syntax_tree *syntax,
    const litryn_authored_result *result, litryn_source_id source_id, litryn_u64 expected_revision,
    size_t expected_length, litryn_authored_handle root, litryn_authored_handle selected_text,
    litryn_authored_profile_projection **out_projection, litryn_authored_profile_block *out_block,
    litryn_authored_profile_context *out_context, litryn_authored_edit_measurement *measurement,
    litryn_authored_edit_capability *capability)
{
    return litryn_edit_project_edit_content(
        NULL, allocator, source, syntax, result, source_id, expected_revision, expected_length,
        root, selected_text, out_projection, out_block, out_context, measurement, capability);
}

/* Acquires/releases its ordinary current projection within this call. Returned
 * domain and optional visible separator are values, with no owned temporary. */
static litryn_result litryn_edit_query_delete_domain(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_delete_domain *out_domain, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement, litryn_edit_visible_separator *out_separator)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_domain == NULL ||
        out_capability == NULL || out_measurement == NULL)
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
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_delete_domain domain = {0};
    litryn_edit_visible_separator separator = {0};
    litryn_authored_handle body;
    litryn_authored_handle child;

    litryn_authored_origin body_origin;
    litryn_authored_profile_projection *projection = NULL;
    litryn_authored_profile_block block = {0};
    litryn_authored_profile_context context = {0};
    litryn_authored_node_info info;
    size_t body_start = 0;
    size_t body_end = request->expected_length;
    status = deletion_body(request, &body, &body_origin, &body_start, &body_end, &capability,
                           &measurement);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_project_edit_root(
        allocator, request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length, request->paragraph,
        litryn_authored_handle_null(), &projection, &block, &context, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (block.kind != LITRYN_AUTHORED_PROFILE_ROOT_PARAGRAPH)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        goto done;
    }
    {
        litryn_authored_origin origin;
        status = litryn_edit_node_whole(request->result, block.paragraph, &origin);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        domain.start = origin.start;
        if (!litryn_edit_add_size(origin.start, origin.length, &domain.end))
        {
            status = LITRYN_ERROR_OVERFLOW;
            goto done;
        }
    }

    status = litryn_authored_result_node(request->result, block.paragraph, &info);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (info.kind != LITRYN_AUTHORED_PARAGRAPH || info.child_count != 1)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        goto done;
    }
    status = litryn_authored_result_child(request->result, block.paragraph, 0, &child);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!litryn_authored_handle_equal(child, request->text))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        goto done;
    }
    size_t count;
    litryn_authored_text_fragment first;
    litryn_authored_text_fragment last;
    status = litryn_authored_result_text_fragment_count(request->result, child, &count);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (count == 0)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    status = litryn_authored_result_text_fragment(request->result, child, 0, &first);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_text_fragment(request->result, child, count - 1, &last);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (first.origin.start != domain.start || last.origin.start > domain.end ||
        last.origin.length > domain.end - last.origin.start)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    const size_t text_end = last.origin.start + last.origin.length;
    if (text_end != domain.end)
    {
        bool whitespace = false, newline = false;

        status = litryn_edit_whitespace_source_range(request->source, request->expected_revision,
                                                     text_end, domain.end, false, &whitespace,
                                                     &newline, &measurement);

        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!whitespace)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            goto done;
        }
        domain.end = text_end;
    }

    litryn_authored_origin whole;
    status = litryn_edit_node_whole(request->result, request->paragraph, &whole);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (domain.start < whole.start || domain.end < domain.start ||
        domain.end - whole.start > whole.length)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    status = paragraph_body_edges(request, body, body_start, body_end, whole, &domain.first,
                                  &domain.last, &capability, &measurement);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    bool first_visible = true;
    for (size_t i = 0; i < block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        status =
            litryn_authored_profile_projection_event(projection, block.first_event + i, &event);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(projection, block.first_event + i,
                                                             &fragment);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        if (out_separator != NULL)
        {
            status = observe_separator(request, &event, fragment, &separator, &measurement);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        if (first_visible)
        {
            domain.suppressed_prefix =
                fragment.origin.start - event.line_prefix + event.suppressed_prefix - domain.start;
            first_visible = false;
        }
        domain.suppressed_suffix =
            domain.end - (fragment.origin.start + fragment.origin.length - event.suppressed_suffix +
                          (event.suppressed_suffix == 0 ? event.ordinary_extension : 0));
    }

done:
    litryn_authored_profile_projection_destroy(projection);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *out_domain = domain;
        if (out_separator != NULL)
        {
            *out_separator = separator;
        }
    }
    *out_capability = capability;
    *out_measurement = measurement;
    return LITRYN_OK;
}

litryn_result litryn_authored_delete_domain_query(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_delete_domain *out_domain, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return litryn_edit_query_delete_domain(allocator, request, out_domain, out_capability,
                                           out_measurement, NULL);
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

/* The objects standing free whole in [from, to) among `node`'s children, or those of its
 * paragraphs and inline scopes. */
static litryn_result free_children(const litryn_authored_text_edit_request *r,
                                   litryn_authored_handle node, size_t from, size_t to,
                                   litryn_vector *out, litryn_authored_edit_measurement *work)
{
    size_t first = 0;
    size_t count = 0;
    litryn_result status = children_from(r, node, from, &first, &count, work);
    /* The child before the first starting there may hold it. */
    for (size_t i = first - (first != 0); status == LITRYN_OK && i < count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        status = position_child_info(r->result, node, i, &child, &info, work);
        status = status == LITRYN_OK ? litryn_edit_node_whole(r->result, child, &origin) : status;
        if (status != LITRYN_OK || origin.start >= to)
        {
            break;
        }
        bool holds = info.child_count && origin.start + origin.length > from;
        bool stands = false;
        if (holds && (info.flags & LITRYN_AUTHORED_NODE_INCOMPLETE))
        {
            /* A body no brace opened yet has no place, and holds none. */
            litryn_authored_handle body;
            litryn_authored_origin place;
            status = litryn_authored_result_child(r->result, child, 0, &body);
            holds =
                status == LITRYN_OK && litryn_edit_node_whole(r->result, body, &place) == LITRYN_OK;
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            status = holds ? free_children(r, child, from, to, out, work) : status;
        }
        else if (!origin.source_entry && origin.start >= from && origin.start + origin.length <= to)
        {
            status = stands_free(r, child, &info, true, &stands, work);
        }
        status = status == LITRYN_OK && stands ? litryn_vector_append(out, &origin, 1) : status;
    }
    return status;
}

litryn_result litryn_authored_free_within(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle content, size_t from, size_t to,
                                          const litryn_vector ends[2], litryn_vector *out,
                                          litryn_authored_edit_measurement *work)
{
    /* In source order: out of the bodies `from` alone stands in, across the one both do, into
     * those `to` alone does. */
    const litryn_authored_held_body *const a = ends[0].data;
    const litryn_authored_held_body *const b = ends[1].data;
    litryn_result status = LITRYN_OK;
    size_t shared = 0;
    while (shared < ends[0].length && shared < ends[1].length &&
           litryn_authored_handle_equal(a[shared].body, b[shared].body))
    {
        ++shared;
    }
    for (size_t i = ends[0].length; status == LITRYN_OK && i > shared; --i)
    {
        status = free_children(r, a[i - 1].body, from, to, out, work);
    }
    status = status == LITRYN_OK
                 ? free_children(r, shared ? a[shared - 1].body : content, from, to, out, work)
                 : status;
    for (size_t i = shared; status == LITRYN_OK && i < ends[1].length; ++i)
    {
        status = free_children(r, b[i].body, from, to, out, work);
    }
    return status;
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
        status = litryn_edit_paragraph_children(
            request->result, &paragraph, litryn_authored_handle_null(), false, &first, &first_kind,
            &last, &last_kind, &selected, measurement, capability);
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

litryn_result litryn_edit_clear_extent(const litryn_authored_paragraph_text_request *request,
                                       const litryn_authored_formatted_text *context, bool spans,
                                       size_t *start, size_t *end,
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    /* A partial logical Paragraph cannot authorize deleting a source wrapper
     * that also owns another Paragraph. Local leaf edits use separate proofs. */
    if (litryn_authored_profile_projection_block_count(context->projection) != 1)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        return LITRYN_OK;
    }
    litryn_result status = LITRYN_OK;
    *start = context->visible_start;
    *end = context->visible_end;
    size_t visible_end = 0;
    for (size_t i = 0; i < context->block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        status = litryn_authored_profile_projection_event(context->projection,
                                                          context->block.first_event + i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            litryn_authored_text_fragment fragment;
            status = litryn_authored_profile_projection_fragment(
                context->projection, context->block.first_event + i, &fragment);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (event.suppressed_prefix + event.suppressed_suffix < fragment.origin.length)
            {
                visible_end =
                    fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
            }
            continue;
        }
        if (event.context == context->block.root_context)
        {
            continue;
        }
        litryn_authored_profile_context scope;
        status =
            litryn_authored_profile_projection_context(context->projection, event.context, &scope);
        ++work->profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_BEGIN)
        {
            const unsigned char *opening;
            size_t length, header_end = 0;
            bool span = false, link = false;
            if (spans)
            {
                status = litryn_edit_span_scope_header(request, scope, &span, &header_end, &link,
                                                       work, capability);
            }
            if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE && !span)
            {
                status = litryn_edit_fixed_scope_header(request, scope, &opening, &length, work,
                                                        capability);
            }
            if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return status;
            }
            if (scope.whole_origin.start < *start)
            {
                *start = scope.whole_origin.start;
            }
            if (scope.whole_origin.start + scope.whole_origin.length > *end)
            {
                *end = scope.whole_origin.start + scope.whole_origin.length;
            }
        }
        else if (visible_end <= scope.open_origin.start + scope.open_origin.length)
        {
            /* Empty/invisible scopes were not selected merely by display. */
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            return status;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_content_owner(const litryn_authored_result *result,
                                        const litryn_authored_content_scope *scope,
                                        litryn_authored_handle *body,
                                        litryn_authored_origin *origin)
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
        return litryn_edit_content_owner(request->result, request->content_scope, body, origin);
    }
    const litryn_authored_paragraph_text_request q = {.source = request->source,
                                                      .syntax = request->syntax,
                                                      .result = request->result,
                                                      .source_id = request->source_id,
                                                      .expected_revision =
                                                          request->expected_revision,
                                                      .expected_length = request->expected_length};
    return deletion_body(&q, body, origin, start, end, capability, work);
}

/* The Text of `paragraph` at its end (`last`) or start: down its first or last children, through
 * scopes, spans and a \\block's or \\quote's body; null when a call holding no text stands
 * there. */
litryn_result litryn_edit_seam_text(const litryn_authored_result *result,
                                    litryn_authored_handle paragraph, bool last,
                                    litryn_authored_handle *out,
                                    litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle node = paragraph;
    for (unsigned depth = 0; depth < 32; ++depth)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(result, node, &info);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_TEXT)
        {
            *out = node;
            return LITRYN_OK;
        }
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_handle body = litryn_authored_handle_null();
            for (size_t e = 0; e < info.entry_count; ++e)
            {
                litryn_authored_entry entry;
                status = litryn_authored_result_entry(result, node, e, &entry);
                ++work->authored_records_inspected;
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                {
                    body = entry.target;
                }
            }
            if (!litryn_authored_handle_is_valid(body))
            {
                return LITRYN_OK;
            }
            node = body;
            continue;
        }
        if (!info.child_count)
        {
            return LITRYN_OK;
        }
        status = litryn_authored_result_child(result, node, last ? info.child_count - 1 : 0, &node);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}
