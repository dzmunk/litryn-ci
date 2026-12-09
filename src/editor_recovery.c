#include "editor_view_internal.h"

#include "syntax_internal.h"

#include <string.h>

/* This is display traversal, not profile traversal. It follows only defined
 * prose children, never argument/value edges or opaque payloads. The strict
 * profile has already rejected the complete presentation owner. */
static bool formatting(litryn_authored_kind kind)
{
    return kind == LITRYN_AUTHORED_STRONG || kind == LITRYN_AUTHORED_EMPHASIS ||
           kind == LITRYN_AUTHORED_STRIKE || kind == LITRYN_AUTHORED_SUPERSCRIPT ||
           kind == LITRYN_AUTHORED_SUBSCRIPT;
}

static bool origin_role(const litryn_authored_result *result, litryn_authored_handle owner,
                        litryn_authored_origin_role role, litryn_authored_origin *out,
                        litryn_result *status)
{
    litryn_authored_node_info info;
    *status = litryn_authored_result_node(result, owner, &info);
    if (*status != LITRYN_OK)
    {
        return false;
    }
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        *status = litryn_authored_result_origin(result, owner, i, &origin);
        if (*status != LITRYN_OK)
        {
            return false;
        }
        if (origin.role == role)
        {
            *out = origin;
            return true;
        }
    }
    return false;
}

static bool prose_container(const litryn_authored_result *result, litryn_authored_handle owner,
                            const litryn_authored_node_info *info, bool root,
                            litryn_authored_handle *body, litryn_result *status)
{
    *body = litryn_authored_handle_null();
    if (info->kind == LITRYN_AUTHORED_PARAGRAPH || info->kind == LITRYN_AUTHORED_CONTENT ||
        formatting(info->kind))
    {
        return true;
    }
    if (info->kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && info->entry_count == 1)
    {
        litryn_authored_construct_info construct;
        litryn_authored_entry entry;
        *status = litryn_authored_result_construct(result, owner, &construct);
        if (*status != LITRYN_OK || (root ||
                                     (construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
                                      construct.core_form != LITRYN_AUTHORED_CORE_BLOCK) ||
                                     info->issue_count != 0))
        {
            return false;
        }
        *status = litryn_authored_result_entry(result, owner, 0, &entry);
        if (*status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            return false;
        }
        litryn_authored_node_info target;
        *status = litryn_authored_result_node(result, entry.target, &target);
        if (*status != LITRYN_OK || target.kind != LITRYN_AUTHORED_CONTENT)
        {
            return false;
        }
        *body = entry.target;
        return true;
    }
    return false;
}

static bool affected(litryn_editor_view *view, litryn_authored_handle owner, size_t depth,
                     litryn_result *status)
{
    const litryn_authored_result *result = view->result;
    litryn_authored_node_info info;
    if (depth == 128)
    {
        return false;
    }
    *status = litryn_authored_result_node(result, owner, &info);
    ++view->measurement.authored_records_inspected;
    if (*status != LITRYN_OK)
    {
        return false;
    }
    if (formatting(info.kind) &&
        (info.issue_count != 0 || (info.flags & (LITRYN_AUTHORED_NODE_INCOMPLETE |
                                                 LITRYN_AUTHORED_NODE_DESCENDANT_ISSUES)) != 0))
    {
        return true;
    }
    litryn_authored_handle body;
    if (!prose_container(result, owner, &info, depth == 0, &body, status))
    {
        return false;
    }
    if (litryn_authored_handle_is_valid(body))
    {
        return affected(view, body, depth + 1, status);
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        *status = litryn_authored_result_child(result, owner, i, &child);
        if (*status != LITRYN_OK)
        {
            return false;
        }
        if (affected(view, child, depth + 1, status))
        {
            return true;
        }
        if (*status != LITRYN_OK)
        {
            return false;
        }
    }
    return false;
}

static litryn_result append(litryn_editor_view *view, litryn_editor_recovery_item item)
{
    if (item.origin.source_entry != 0 || item.origin.start > view->source_length ||
        item.origin.length > view->source_length - item.origin.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    item.block = view->blocks.length - 1;
    const size_t before = view->recovery.capacity;
    litryn_result status = litryn_vector_append(&view->recovery, &item, 1);
    if (status == LITRYN_OK && before != view->recovery.capacity)
    {
        const size_t bytes = (view->recovery.capacity - before) * sizeof(item);
        if (bytes > SIZE_MAX - view->measurement.allocated_bytes)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        view->measurement.allocated_bytes += bytes;
        ++view->measurement.allocation_calls;
    }
    return status;
}

/* Gaps are source evidence, not invented Paragraphs. Whitespace stays visible;
 * comments/unrecognized syntax are labeled source islands, never parsed again. */
static litryn_result gap(litryn_editor_view *view, const litryn_source *source,
                         litryn_editor_recovery_item item, size_t start, size_t end)
{
    if (start >= end)
    {
        return LITRYN_OK;
    }
    item.kind = LITRYN_EDITOR_RECOVERY_GAP;
    item.origin.start = start;
    item.origin.length = end - start;
    unsigned char bytes[256];
    for (size_t cursor = start; cursor < end;)
    {
        const size_t length = end - cursor < sizeof(bytes) ? end - cursor : sizeof(bytes);
        litryn_result status = litryn_source_copy(source, view->revision, cursor, length, bytes);
        if (status != LITRYN_OK)
        {
            return status;
        }
        view->measurement.source_bytes_inspected += length;
        for (size_t i = 0; i < length; ++i)
        {
            if (bytes[i] != ' ' && bytes[i] != '\t' && bytes[i] != '\r' && bytes[i] != '\n')
            {
                item.kind = LITRYN_EDITOR_RECOVERY_SOURCE;
            }
        }
        cursor += length;
    }
    return append(view, item);
}

/* Seek the wrapper's first byte, ascend to its exact canonical envelope, then
 * inspect only direct children. Subtrees and unrelated owners are skipped.
 * Never infer delimiter absence from descendant flags or source spelling. */
static size_t missing_closer(litryn_editor_view *view, const litryn_syntax_tree *syntax,
                             const litryn_editor_recovery_item *item)
{
    if (!formatting(item->owner_kind) || item->origin.length == 0)
    {
        return SIZE_MAX;
    }
    const litryn_syntax_kind kind =
        item->owner_kind == LITRYN_AUTHORED_STRONG        ? LITRYN_SYNTAX_STRONG
        : item->owner_kind == LITRYN_AUTHORED_EMPHASIS    ? LITRYN_SYNTAX_EMPHASIS
        : item->owner_kind == LITRYN_AUTHORED_SUPERSCRIPT ? LITRYN_SYNTAX_SUPERSCRIPT
        : item->owner_kind == LITRYN_AUTHORED_SUBSCRIPT   ? LITRYN_SYNTAX_SUBSCRIPT
                                                          : LITRYN_SYNTAX_STRIKE;
    size_t entry = litryn_blocks_find(&syntax->records, 0, item->origin.start);
    for (size_t depth = 0; entry != LITRYN_SYNTAX_NONE && depth < 128; ++depth)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++view->measurement.syntax_records_inspected;
        if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            return SIZE_MAX;
        }
        size_t prefix[LITRYN_BLOCK_METRICS];
        litryn_blocks_prefix(&syntax->records, entry, prefix);
        if (record->as.node.kind == kind && prefix[0] == item->origin.start &&
            record->as.node.length == item->origin.length)
        {
            size_t child;
            if (litryn_syntax_tree_first_child(syntax, prefix[1], &child) != LITRYN_OK)
            {
                return SIZE_MAX;
            }
            while (child != LITRYN_SYNTAX_NONE)
            {
                litryn_syntax_node_info info;
                ++view->measurement.syntax_records_inspected;
                if (litryn_syntax_tree_node(syntax, child, &info) != LITRYN_OK)
                {
                    return SIZE_MAX;
                }
                if (info.kind == LITRYN_SYNTAX_MISSING && info.length == 0 &&
                    info.expected == LITRYN_SYNTAX_EXPECT_BYTE && info.expected_byte == '}')
                {
                    return info.start;
                }
                if (litryn_syntax_tree_next_sibling(syntax, child, &child) != LITRYN_OK)
                {
                    return SIZE_MAX;
                }
            }
            return SIZE_MAX;
        }
        entry = litryn_syntax_parent_entry(syntax, entry);
    }
    return SIZE_MAX;
}

static litryn_result project(litryn_editor_view *view, const litryn_source *source,
                             const litryn_syntax_tree *syntax, litryn_authored_handle owner,
                             size_t depth)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(view->result, owner, &info);
    ++view->measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_editor_recovery_item item = {.owner = owner, .owner_kind = info.kind};
    if (!origin_role(view->result, owner, LITRYN_AUTHORED_ORIGIN_WHOLE, &item.origin, &status))
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    item.has_opener = origin_role(view->result, owner, LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER,
                                  &item.opener, &status);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t closer = info.issue_count == 0 ? SIZE_MAX : missing_closer(view, syntax, &item);
    for (size_t i = 0; i < info.issue_count; ++i)
    {
        item.kind = LITRYN_EDITOR_RECOVERY_DIAGNOSTIC;
        item.has_issue = true;
        status = litryn_authored_result_issue(view->result, owner, i, &item.issue);
        if (status == LITRYN_OK)
        {
            item.missing_closer = closer != SIZE_MAX && item.issue.has_origin &&
                                  item.issue.domain == LITRYN_AUTHORED_ISSUE_SYNTAX &&
                                  item.issue.code == LITRYN_SYNTAX_DIAG_MISSING &&
                                  item.issue.origin.start == closer &&
                                  item.issue.origin.length == 0;
            status = append(view, item);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    item.has_issue = false;
    item.missing_closer = false;
    item.issue = (litryn_authored_issue){0};
    if (info.kind == LITRYN_AUTHORED_TEXT)
    {
        size_t count;
        status = litryn_authored_result_text_fragment_count(view->result, owner, &count);
        if (status != LITRYN_OK)
        {
            return status;
        }
        size_t cursor = item.origin.start;
        const size_t end = cursor + item.origin.length;
        for (size_t i = 0; i < count; ++i)
        {
            status = litryn_authored_result_text_fragment(view->result, owner, i, &item.fragment);
            if (status != LITRYN_OK)
            {
                return status;
            }
            status = gap(view, source, item, cursor, item.fragment.origin.start);
            if (status != LITRYN_OK)
            {
                return status;
            }
            item.kind = LITRYN_EDITOR_RECOVERY_TEXT;
            item.origin = item.fragment.origin;
            status = append(view, item);
            if (status != LITRYN_OK)
            {
                return status;
            }
            cursor = item.origin.start + item.origin.length;
        }
        return gap(view, source, item, cursor, end);
    }
    litryn_authored_handle body;
    if (depth == 128 || !prose_container(view->result, owner, &info, depth == 0, &body, &status))
    {
        if (status != LITRYN_OK)
        {
            return status;
        }
        item.kind = LITRYN_EDITOR_RECOVERY_SOURCE;
        return item.origin.length == 0 ? LITRYN_OK : append(view, item);
    }
    if (litryn_authored_handle_is_valid(body))
    {
        return project(view, source, syntax, body, depth + 1);
    }
    size_t cursor = item.origin.start;
    size_t end = cursor + item.origin.length;
    litryn_authored_origin close;
    if (item.has_opener)
    {
        cursor = item.opener.start + item.opener.length;
    }
    else if (formatting(info.kind))
    {
        /* An exact core name without a body is still formatting syntax, not
         * prose. Its direct Missing Content child supplies the diagnostic. */
        cursor = end;
    }
    if (origin_role(view->result, owner, LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER, &close, &status))
    {
        end = close.start;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t i = 0; i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_origin child_origin;
        status = litryn_authored_result_child(view->result, owner, i, &child);
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_authored_node_info child_info;
        status = litryn_authored_result_node(view->result, child, &child_info);
        ++view->measurement.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (formatting(info.kind) && child_info.kind == LITRYN_AUTHORED_MISSING)
        {
            /* Keep the zero-width issue's actual location, but identify its
             * owning wrapper. No source island or writable caret is invented. */
            litryn_editor_recovery_item diagnostic = item;
            diagnostic.kind = LITRYN_EDITOR_RECOVERY_DIAGNOSTIC;
            diagnostic.has_issue = true;
            for (size_t j = 0; j < child_info.issue_count; ++j)
            {
                status = litryn_authored_result_issue(view->result, child, j, &diagnostic.issue);
                if (status == LITRYN_OK)
                {
                    status = append(view, diagnostic);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            continue;
        }
        if (!origin_role(view->result, child, LITRYN_AUTHORED_ORIGIN_WHOLE, &child_origin, &status))
        {
            return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
        }
        /* A construct's Content includes its braces. Do not duplicate the
         * opener/header as a gap before that complete child envelope. */
        if (child_origin.start > cursor)
        {
            status = gap(view, source, item, cursor, child_origin.start);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        status = project(view, source, syntax, child, depth + 1);
        if (status != LITRYN_OK)
        {
            return status;
        }
        cursor = child_origin.start + child_origin.length;
    }
    return gap(view, source, item, cursor, end);
}

litryn_result litryn_editor_view_recover(litryn_editor_view *view, const litryn_source *source,
                                         const litryn_syntax_tree *syntax,
                                         litryn_authored_handle owner)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(view->result, owner, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_handle body;
    if ((info.kind != LITRYN_AUTHORED_PARAGRAPH &&
         info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION) ||
        !prose_container(view->result, owner, &info, true, &body, &status) ||
        !affected(view, owner, 0, &status))
    {
        return status;
    }
    litryn_editor_view_block *block =
        &((litryn_editor_view_block *)view->blocks.data)[view->blocks.length - 1];
    block->first_recovery = view->recovery.length;
    status = project(view, source, syntax, owner, 0);
    if (status == LITRYN_OK)
    {
        block->recovery_count = view->recovery.length - block->first_recovery;
    }
    return status;
}

size_t litryn_editor_view_recovery_count(const litryn_editor_view *view)
{
    return view == NULL ? 0 : view->recovery.length;
}

litryn_result litryn_editor_view_recovery_at(const litryn_editor_view *view, size_t index,
                                             litryn_editor_recovery_item *out_item)
{
    if (view == NULL || out_item == NULL || index >= view->recovery.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_item = ((const litryn_editor_recovery_item *)view->recovery.data)[index];
    return LITRYN_OK;
}

static const char *label(const litryn_editor_recovery_item *item)
{
    if (item->missing_closer)
    {
        if (item->owner_kind == LITRYN_AUTHORED_STRONG)
        {
            return "[unclosed \\strong]";
        }
        if (item->owner_kind == LITRYN_AUTHORED_EMPHASIS)
        {
            return "[unclosed \\emph]";
        }
        if (item->owner_kind == LITRYN_AUTHORED_STRIKE)
        {
            return "[unclosed \\strike]";
        }
        if (item->owner_kind == LITRYN_AUTHORED_SUPERSCRIPT)
        {
            return "[unclosed ^{]";
        }
        if (item->owner_kind == LITRYN_AUTHORED_SUBSCRIPT)
        {
            return "[unclosed _{]";
        }
    }
    if (item->owner_kind == LITRYN_AUTHORED_STRONG)
    {
        return "[invalid \\strong]";
    }
    if (item->owner_kind == LITRYN_AUTHORED_EMPHASIS)
    {
        return "[invalid \\emph]";
    }
    if (item->owner_kind == LITRYN_AUTHORED_STRIKE)
    {
        return "[invalid \\strike]";
    }
    if (item->owner_kind == LITRYN_AUTHORED_SUPERSCRIPT)
    {
        return "[invalid ^{]";
    }
    if (item->owner_kind == LITRYN_AUTHORED_SUBSCRIPT)
    {
        return "[invalid _{]";
    }
    return "[source issue]";
}

litryn_result litryn_editor_view_copy_recovery_text(const litryn_editor_view *view, size_t index,
                                                    const litryn_source *source,
                                                    litryn_source_id source_id, litryn_u64 revision,
                                                    size_t source_length, unsigned char *output,
                                                    size_t capacity, size_t *out_length)
{
    litryn_editor_recovery_item item;
    if (out_length == NULL || (output == NULL && capacity != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_editor_view_recovery_at(view, index, &item);
    if (status == LITRYN_OK)
    {
        status =
            litryn_editor_view_validate_source(view, source, source_id, revision, source_length);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const char *synthetic = item.kind == LITRYN_EDITOR_RECOVERY_DIAGNOSTIC ? label(&item) : NULL;
    const bool escaped = item.kind == LITRYN_EDITOR_RECOVERY_TEXT &&
                         (item.fragment.kind == LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION ||
                          item.fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
                          item.fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                          item.fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE);
    /* A prose escape writes ASCII punctuation or a soft hyphen (`\\-`); an explicit space is ' ',
     * a tab or a `\\space(kind)` scalar. Each is written as its UTF-8, one to three bytes. */
    const litryn_u32 scalar = escaped ? item.fragment.value : 0;
    if (escaped && (scalar > 0xffffu || (scalar >= 0xd800u && scalar <= 0xdfffu)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t scalar_length = scalar < 0x80u ? 1 : scalar < 0x800u ? 2 : 3;
    const size_t length = synthetic != NULL ? strlen(synthetic)
                          : escaped         ? scalar_length
                                            : item.origin.length;
    if (capacity != 0 && capacity < length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (capacity != 0 && length != 0)
    {
        if (synthetic != NULL)
        {
            memcpy(output, synthetic, length);
        }
        else if (escaped && scalar_length == 1)
        {
            output[0] = (unsigned char)scalar;
        }
        else if (escaped && scalar_length == 2)
        {
            output[0] = (unsigned char)(0xc0u | (scalar >> 6));
            output[1] = (unsigned char)(0x80u | (scalar & 0x3fu));
        }
        else if (escaped)
        {
            output[0] = (unsigned char)(0xe0u | (scalar >> 12));
            output[1] = (unsigned char)(0x80u | ((scalar >> 6) & 0x3fu));
            output[2] = (unsigned char)(0x80u | (scalar & 0x3fu));
        }
        else
        {
            status = litryn_source_copy(source, revision, item.origin.start, length, output);
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
    }
    *out_length = length;
    return LITRYN_OK;
}
