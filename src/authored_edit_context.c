#include "authored_edit_context.h"
#include "authored_edit.h"
#include "source_cursor.h"
#include "space_kind.h"
#include "syntax_internal.h"
#include <string.h>

/* Skip only the native presentation input, never a value or unresolved call. */
static bool presentation_content(const litryn_authored_text_edit_request *request, size_t entry,
                                 litryn_authored_edit_measurement *work, size_t limit,
                                 bool *limited)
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
            static const char *const scopes[] = {"format",  "color", "block", "align",  "heading",
                                                 "link",    "list",  "item",  "figure", "caption",
                                                 "nobreak", "quote", "title", "author", "table",
                                                 "row",     "cell"};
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
        litryn_result status = litryn_edit_leaf_at(syntax, position, &entry, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        record = litryn_syntax_record_at(syntax, entry);
        start = litryn_edit_record_start(syntax, entry);
        if (!fragment_kind_matches(fragment.kind, record->as.node.kind) ||
            record->as.node.length > SIZE_MAX - start || start + record->as.node.length <= position)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t next = start + record->as.node.length;
        position = next < end ? next : end;
    }
    return LITRYN_OK;
}

/* Range queries prune the path, but only real ownership edges and exact handle
 * equality prove membership. Never cross a generic invocation or a value node. */
litryn_result litryn_edit_scoped_owner(const litryn_authored_text_edit_request *request,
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
    litryn_authored_owner_near *const near = request->near;
    *found = false;
    for (size_t depth = 0;; ++depth)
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
        bool body = false;
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(request->result, current, &construct);
            if (status != LITRYN_OK)
            {
                return status;
            }
            const litryn_authored_core_form core = construct.core_form;
            /* A native block that closes at recovery still owns its Content. The literal itself
             * needs both delimiters. Follow the actual body edge in either case. */
            body = (construct.closes && litryn_authored_core_scope(core)) ||
                   (construct.complete &&
                    (core == LITRYN_AUTHORED_CORE_CODE || core == LITRYN_AUTHORED_CORE_LISTING));
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT && info.kind != LITRYN_AUTHORED_PARAGRAPH &&
            info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
            info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE &&
            info.kind != LITRYN_AUTHORED_SUPERSCRIPT && info.kind != LITRYN_AUTHORED_SUBSCRIPT &&
            !body)
        {
            return LITRYN_OK;
        }
        litryn_authored_handle next = litryn_authored_handle_null();
        size_t first = 0;
        size_t end = body ? info.entry_count : info.child_count;
        /* Lowered child ownership is in disjoint source order. A nonempty
         * target can belong only to the first child ending after its start.
         * Keep entry/value traversal and empty-boundary ambiguity separate. */
        const bool ordered = !body && target.length;
        size_t *const last = ordered && near && depth < sizeof(near->child) / sizeof(*near->child)
                                 ? &near->child[depth]
                                 : NULL;
        const size_t hint = last ? *last : SIZE_MAX;
        while (first < end)
        {
            /* The last one's child or the one after it, else the middle one. */
            const bool there = hint >= first && hint < end;
            const bool after = first && first - 1 == hint;
            const size_t i = !ordered ? first++
                             : there  ? hint
                             : after  ? first
                                      : first + (end - first) / 2;
            if (remaining == 0)
            {
                return LITRYN_ERROR_LIMIT;
            }
            --remaining;
            ++work->authored_records_inspected;
            litryn_authored_handle child;
            litryn_authored_origin origin;
            if (body)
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
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (litryn_authored_handle_equal(child, request->target))
            {
                origin = target;
            }
            else
            {
                status = litryn_edit_node_whole(request->result, child, &origin);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            if (ordered)
            {
                if (origin.source_entry != target.source_entry)
                {
                    return LITRYN_OK;
                }
                if (origin.start > target.start)
                {
                    end = i;
                    continue;
                }
                if (target.start - origin.start >= origin.length)
                {
                    first = i + 1;
                    continue;
                }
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
            if (last)
            {
                *last = i;
            }
            if (ordered)
            {
                break;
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
 * comment (litryn_source_comment_prefix_hazard). */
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

/* From the supplied Content through the actual authored children to this Text and its
 * matching syntax. Keep each fragment only for the checks that need it. */
static litryn_result text_range(const litryn_authored_text_edit_request *request,
                                litryn_authored_content_scope scope,
                                litryn_authored_edit_selection *out,
                                litryn_authored_edit_measurement *measurement,
                                litryn_authored_edit_capability *capability)
{
    litryn_authored_node_info info;
    size_t start = 0;
    size_t end = 0;
    size_t fragments;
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
    litryn_authored_node_info body_info;
    status = litryn_authored_result_node(request->result, scope.content, &body_info);
    if (status != LITRYN_OK || body_info.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool found = false;
    status = litryn_edit_scoped_owner(request, scope, measurement, &found);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!found)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    if ((info.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE |
                       LITRYN_AUTHORED_NODE_HAS_ISSUES | LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) !=
            0 ||
        info.issue_count != 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
        return LITRYN_OK;
    }
    status =
        litryn_authored_result_text_fragment_count(request->result, request->target, &fragments);
    if (status != LITRYN_OK || !fragments ||
        fragments > SIZE_MAX / sizeof(litryn_authored_text_fragment))
    {
        return status == LITRYN_OK ? LITRYN_ERROR_OVERFLOW : status;
    }
    if (fragments > scope.records ||
        fragments * sizeof(litryn_authored_text_fragment) > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    for (size_t i = 0; i < fragments; ++i)
    {
        litryn_authored_text_fragment fragment;
        status =
            litryn_authored_result_text_fragment(request->result, request->target, i, &fragment);
        ++measurement->text_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (fragment.kind == LITRYN_AUTHORED_TEXT_INVALID || fragment.origin.source_entry != 0 ||
            fragment.origin.length == 0 || (i != 0 && fragment.origin.start < end) ||
            fragment.origin.length > SIZE_MAX - fragment.origin.start)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
            return LITRYN_OK;
        }
        /* A literal payload has its own check during capture. */
        if (fragment.kind == LITRYN_AUTHORED_TEXT_VERBATIM)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            return LITRYN_OK;
        }
        if (i == 0)
        {
            start = fragment.origin.start;
        }
        else if (fragment.origin.start != end)
        {
            bool hole = false;
            status = comment_hole(request, end, fragment.origin.start, &hole, measurement);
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
        end = fragment.origin.start + fragment.origin.length;
        status = validate_fragment_syntax(request->syntax, fragment, measurement, scope.records);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (i == 0)
        {
            if (measurement->syntax_records_inspected >= scope.records)
            {
                return LITRYN_ERROR_LIMIT;
            }
            status = litryn_edit_leaf_at(request->syntax, fragment.origin.start, &first_leaf,
                                         measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
    }
    if (end - start > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    bool paragraph = false;
    size_t entry = first_leaf;
    size_t owner = LITRYN_SYNTAX_NONE;
    while (entry != LITRYN_SYNTAX_NONE)
    {
        if (measurement->syntax_records_inspected >= scope.records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
        ++measurement->syntax_records_inspected;
        if (record->as.node.kind == LITRYN_SYNTAX_PARAGRAPH)
        {
            paragraph = true;
        }
        bool limited = false;
        const bool transparent =
            record->as.node.kind == LITRYN_SYNTAX_CONTENT &&
            presentation_content(request, entry, measurement, scope.records, &limited);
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
    if (!paragraph || owner == LITRYN_SYNTAX_NONE)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        return LITRYN_OK;
    }
    if (measurement->authored_records_inspected >= scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_origin body;
    status = litryn_edit_node_whole(request->result, scope.content, &body);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (body.source_entry || litryn_edit_record_start(request->syntax, owner) != body.start ||
        litryn_syntax_record_at(request->syntax, owner)->as.node.length != body.length)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    *out = (litryn_authored_edit_selection){.start = start,
                                            .length = end - start,
                                            .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                            .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    return LITRYN_OK;
}

litryn_result litryn_authored_content_text_query(const litryn_authored_text_edit_request *request,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_edit_selection *out_selection,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (request == NULL || out_selection == NULL || out_capability == NULL || !scope.records ||
        !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->expected_length > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_result status = litryn_authored_edit_validate_state(
        request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = text_range(request, scope, out_selection, &work, &capability);
    if (status == LITRYN_OK)
    {
        *out_capability = capability;
        if (out_measurement != NULL)
        {
            *out_measurement = work;
        }
    }
    return status;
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

typedef enum litryn_edit_anchor
{
    LITRYN_EDIT_IN_LINE,
    LITRYN_EDIT_APART,
    LITRYN_EDIT_MARGIN,
    LITRYN_EDIT_FREE
} litryn_edit_anchor;

/* The placement of an object that may stand on its own line (LANGUAGE §5). */
static litryn_result anchor_placement(const litryn_authored_text_edit_request *r,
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

static litryn_result blank_to_edge(const litryn_authored_text_edit_request *request, size_t at,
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
 * (`anchor: free`) or a margin note (`anchor: outside` or `inside`). */
static litryn_result stands_free(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle call, const litryn_authored_node_info *info,
                                 bool *out, litryn_authored_edit_measurement *work)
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
    status = anchor_placement(r, call, info->entry_count, &place, work);
    *out = status == LITRYN_OK &&
           (place == LITRYN_EDIT_MARGIN ||
            (place == LITRYN_EDIT_FREE && construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED));
    return status;
}

/* Moves *cursor past `child` where it is a free anchor, blank
 * text or a separator, with only blank bytes before it; *out false otherwise. */
static litryn_result free_anchor(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle child,
                                 const litryn_authored_node_info *info, size_t *cursor, size_t end,
                                 bool *out, litryn_authored_edit_measurement *work)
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
                   ? blank_to_edge(r, *cursor, origin.start + origin.length, out, work)
                   : LITRYN_OK;
    }
    bool stands = false;
    status = origin.start < *cursor ? LITRYN_OK : stands_free(r, child, info, &stands, work);
    if (status != LITRYN_OK || !stands)
    {
        return status;
    }
    status = blank_to_edge(r, *cursor, origin.start, out, work);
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
    *count = info.child_count;
    size_t low = 0;
    size_t high = *count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        litryn_authored_handle child;
        status = litryn_authored_result_child(r->result, node, middle, &child);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_authored_origin origin;
        status = litryn_edit_node_whole(r->result, child, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (origin.start < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    *first = low;
    return LITRYN_OK;
}

litryn_result litryn_authored_free_run(const litryn_authored_text_edit_request *r,
                                       litryn_authored_handle content, size_t end, size_t *cursor,
                                       litryn_authored_edit_measurement *work)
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
            status = status == LITRYN_OK ? free_anchor(r, child, &info, cursor, end, &passes, work)
                                         : status;
            passes = passes && status == LITRYN_OK;
        }
    }
    return status;
}

/* Move *from before the free anchors ending the first `count` children of `node`. */
static litryn_result free_back(const litryn_authored_text_edit_request *r,
                               litryn_authored_handle node, size_t count, size_t *from, bool *all,
                               litryn_authored_edit_measurement *work)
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
            status = status == LITRYN_OK ? free_back(r, child, before, &first, all, work) : status;
            *from = *all ? first : *from;
        }
        else if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_TEXT &&
                 origin.start + origin.length > *from)
        {
            status = blank_to_edge(r, origin.start, *from, all, work);
        }
        else if (status == LITRYN_OK)
        {
            size_t cursor = origin.start;
            status = free_anchor(r, child, &info, &cursor, *from, all, work);
            if (status == LITRYN_OK && *all && cursor != origin.start)
            {
                status = blank_to_edge(r, cursor, *from, all, work);
                *from = *all ? origin.start : *from;
            }
        }
    }
    return status;
}

litryn_result litryn_authored_free_before(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle content, size_t at, size_t *from,
                                          litryn_authored_edit_measurement *work)
{
    *from = at;
    size_t before = 0;
    size_t unused = 0;
    bool all;
    const litryn_result status = children_from(r, content, at, &before, &unused, work);
    return status == LITRYN_OK ? free_back(r, content, before, from, &all, work) : status;
}

/* Whether what is wrong with a body itself is that it has no closer, and nothing else. */
static litryn_result body_unclosed(const litryn_authored_result *result,
                                   litryn_authored_handle content,
                                   const litryn_authored_node_info *info, bool *out)
{
    litryn_authored_issue issue;
    *out = false;
    if (info->issue_count != 1)
    {
        return LITRYN_OK;
    }
    const litryn_result r = litryn_authored_result_issue(result, content, 0, &issue);
    *out = r == LITRYN_OK && issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
           issue.code == LITRYN_SYNTAX_DIAG_MISSING;
    return r;
}

litryn_result litryn_edit_content_interior(const litryn_authored_text_edit_request *r,
                                           litryn_authored_content_scope scope, bool marker,
                                           size_t *start, size_t *end,
                                           litryn_authored_edit_measurement *work,
                                           litryn_authored_edit_capability *capability)
{
    const litryn_result valid = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (valid != LITRYN_OK)
    {
        return valid;
    }
    if (r->expected_length > scope.bytes || r->syntax->records.count > scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, scope.content, &info);
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONTENT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* A problem in another paragraph of the body leaves text and empty lines their own: the body
     * stands between its delimiters, proved below, or goes on to its end where a brace missing in
     * that paragraph took the closer. An empty block's own body has no problem. */
    const litryn_u32 problems =
        marker ? LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_HAS_ISSUES : ~UINT32_C(0);
    bool unclosed = false;
    status = marker ? body_unclosed(r->result, scope.content, &info, &unclosed) : LITRYN_OK;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!unclosed && ((info.flags & problems) || info.issue_count))
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    litryn_authored_handle root;
    status = litryn_authored_result_root_content(r->result, &root);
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
        litryn_authored_origin root_origin;
        status = litryn_edit_node_whole(r->result, root, &root_origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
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
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER)
        {
            close = origin;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            body = origin;
        }
    }
    const size_t body_end = body.start + body.length;
    if (!open.length || open.start + open.length != body.start ||
        (close.length && body_end != close.start))
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        return LITRYN_OK;
    }
    *start = body.start;
    *end = body_end;
    return LITRYN_OK;
}
