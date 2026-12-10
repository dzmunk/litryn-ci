#include "authored_edit_format.h"
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include "source_cursor.h"
#include "syntax_internal.h"
#include <string.h>

static bool scope_kind(litryn_syntax_kind syntax, litryn_authored_wrapper_kind *out)
{
    switch (syntax)
    {
        case LITRYN_SYNTAX_STRONG:
            *out = LITRYN_AUTHORED_WRAPPER_STRONG;
            return true;
        case LITRYN_SYNTAX_EMPHASIS:
            *out = LITRYN_AUTHORED_WRAPPER_EMPHASIS;
            return true;
        case LITRYN_SYNTAX_STRIKE:
            *out = LITRYN_AUTHORED_WRAPPER_STRIKE;
            return true;
        case LITRYN_SYNTAX_SUPERSCRIPT:
            *out = LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT;
            return true;
        case LITRYN_SYNTAX_SUBSCRIPT:
            *out = LITRYN_AUTHORED_WRAPPER_SUBSCRIPT;
            return true;
        default:
            return false;
    }
}

/* Walk one current CST ancestry, innermost first. No projection or Text copy.
 * A second pass fills the caller's exactly sized path when it exceeds the stack. */
static litryn_result scope_path(const litryn_authored_inline_format_request *request,
                                const litryn_edit_text_context *text,
                                litryn_edit_format_scope *scopes, size_t capacity,
                                size_t *out_count, litryn_authored_edit_measurement *work,
                                litryn_authored_edit_capability *capability)
{
    size_t entry;
    size_t count = 0;
    litryn_result status = litryn_edit_leaf_at(request->syntax, text->start, &entry, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    while (entry != text->paragraph_entry)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
        ++work->syntax_records_inspected;
        if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_authored_wrapper_kind kind;
        if (scope_kind(record->as.node.kind, &kind))
        {
            if (count < capacity)
            {
                litryn_edit_format_scope *scope = &scopes[count];
                scope->entry = entry;
                scope->kind = kind;
                (void)litryn_authored_wrapper_description(kind, &scope->spelling);
                scope->start = litryn_edit_record_start(request->syntax, entry);
                if (scope->start > request->expected_length ||
                    record->as.node.length <= scope->spelling.opening_length ||
                    record->as.node.length > request->expected_length - scope->start)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                scope->end = scope->start + record->as.node.length;
                scope->close = scope->end - 1;
                unsigned char close = 0;
                status = litryn_edit_fixed_header_end(request->source, request->expected_revision,
                                                      request->syntax, entry, &scope->open_end,
                                                      work, capability);
                if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE)
                {
                    status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                     scope->close, &close, work);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (*capability != LITRYN_AUTHORED_EDIT_CAPABLE || close != '}' ||
                    text->start < scope->open_end || text->end > scope->close)
                {
                    *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                    return LITRYN_OK;
                }
            }
            ++count;
        }
        else if (record->as.node.kind == LITRYN_SYNTAX_CONTENT ||
                 (record->as.node.kind == LITRYN_SYNTAX_CONSTRUCT &&
                  !((text->fragments[0].kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                     text->fragments[0].kind == LITRYN_AUTHORED_TEXT_HARD_BREAK) &&
                    litryn_edit_record_start(request->syntax, entry) ==
                        text->fragments[0].origin.start &&
                    record->as.node.length == text->fragments[0].origin.length)))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            return LITRYN_OK;
        }
        entry = litryn_syntax_parent_entry(request->syntax, entry);
        if (entry == LITRYN_SYNTAX_NONE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *out_count = count;
    return LITRYN_OK;
}

/* A duplicated scope must have a complete, comment-free fixed-format subtree.
 * Inspect its CST once, rather than rescanning every enclosing scope. */
static bool clean_scope(const litryn_syntax_tree *syntax, size_t entry,
                        litryn_authored_edit_measurement *work)
{
    const litryn_syntax_record *root = litryn_syntax_record_at(syntax, entry);
    for (size_t i = entry; i < entry + root->as.node.entries; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, i);
        ++work->syntax_records_inspected;
        if (record->type != LITRYN_SYNTAX_RECORD_NODE)
        {
            continue;
        }
        if (record->as.node.flags != 0 || record->as.node.kind == LITRYN_SYNTAX_COMMENT ||
            record->as.node.kind == LITRYN_SYNTAX_CONSTRUCT ||
            record->as.node.kind == LITRYN_SYNTAX_CONTENT)
        {
            return false;
        }
    }
    return true;
}

static bool supported_selection(const litryn_edit_text_context *text, size_t start, size_t end)
{
    if (!litryn_edit_utf8_well_formed(text->bytes, text->end - text->start))
    {
        return false;
    }
    for (size_t i = 0; i < text->fragment_count; ++i)
    {
        const litryn_authored_text_fragment fragment = text->fragments[i];
        if (fragment.origin.start >= end || fragment.origin.start + fragment.origin.length <= start)
        {
            continue;
        }
        switch (fragment.kind)
        {
            case LITRYN_AUTHORED_TEXT_LITERAL_BYTES:
            case LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION:
            case LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE:
            case LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE:
                break;
            default:
                return false;
        }
    }
    return true;
}

/* Whitespace joined to whitespace would merge into one space, and a `^` or `_` joined to a `{`
 * would make a prose script of the group (LANGUAGE_12 §12). A hyphen joined to a hyphen is text
 * except as a comment's opener at a line's start, which the comment checks find. */
bool litryn_edit_format_joined_punctuation(unsigned char left, unsigned char right)
{
    return (litryn_edit_format_whitespace(left) && litryn_edit_format_whitespace(right)) ||
           ((left == '^' || left == '_') && right == '{');
}

/* Inspect the actual two prospective joins for comments, whitespace and attachment. */
static litryn_result format_boundaries(const litryn_authored_inline_format_request *request,
                                       const litryn_authored_plan_edit edits[2],
                                       litryn_authored_edit_measurement *work,
                                       litryn_authored_edit_capability *capability)
{
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        unsigned char left = 0;
        unsigned char right = 0;
        const size_t end = edit.start + edit.delete_length;
        litryn_result status = LITRYN_OK;
        if (edit.start != 0)
        {
            status = litryn_edit_source_byte(request->source, request->expected_revision,
                                             edit.start - 1, &left, work);
        }
        if (status == LITRYN_OK && end < request->expected_length)
        {
            status = litryn_edit_source_byte(request->source, request->expected_revision, end,
                                             &right, work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if ((edit.insert_length == 0 && litryn_edit_format_joined_punctuation(left, right)) ||
            (edit.insert_length != 0 && right == '{'))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* One scope-boundary operation for retained prefix/suffix and filtered selected
 * content. Payload capacity is proved from twice the current canonical path. */
void litryn_edit_format_split_boundary(const litryn_edit_format_scope *scopes, size_t count,
                                       litryn_authored_wrapper_kind kind, size_t position,
                                       bool left, unsigned char *payload,
                                       litryn_authored_plan_edit *edit)
{
    size_t affected = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (scopes[i].kind == kind)
        {
            affected = i + 1;
        }
    }
    size_t edge = position;
    size_t empty = 0;
    size_t at = 0;
    while (empty < affected && (left ? scopes[empty].open_end : scopes[empty].close) == edge)
    {
        edge = left ? scopes[empty].start : scopes[empty].end;
        ++empty;
    }
    if (left)
    {
        for (size_t i = empty; i < affected; ++i)
        {
            payload[at++] = '}';
        }
        for (size_t i = affected; i-- != 0;)
        {
            if (scopes[i].kind != kind)
            {
                memcpy(payload + at, scopes[i].spelling.opening, scopes[i].spelling.opening_length);
                at += scopes[i].spelling.opening_length;
            }
        }
    }
    else
    {
        for (size_t i = 0; i < affected; ++i)
        {
            if (scopes[i].kind != kind)
            {
                payload[at++] = '}';
            }
        }
        for (size_t i = affected; i-- > empty;)
        {
            memcpy(payload + at, scopes[i].spelling.opening, scopes[i].spelling.opening_length);
            at += scopes[i].spelling.opening_length;
        }
    }
    *edit = (litryn_authored_plan_edit){.start = left ? edge : position,
                                        .delete_length = left ? position - edge : edge - position,
                                        .insert = payload,
                                        .insert_length = at};
}

litryn_result
litryn_edit_format_projection_path(const litryn_authored_profile_projection *projection,
                                   const litryn_edit_format_scope *all, size_t context,
                                   litryn_edit_format_scope *path, size_t *out_count)
{
    size_t count = 0;
    while (context != LITRYN_AUTHORED_PROFILE_INDEX_NONE)
    {
        litryn_authored_profile_context scope;
        litryn_result status =
            litryn_authored_profile_projection_context(projection, context, &scope);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH)
        {
            break;
        }
        path[count++] = all[context];
        if (scope.parent >= context)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        context = scope.parent;
    }
    *out_count = count;
    return LITRYN_OK;
}

bool litryn_edit_format_effective(litryn_authored_profile_context context,
                                  litryn_authored_wrapper_kind kind)
{
    const litryn_authored_profile_mark mark =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG        ? context.effective_strong
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS    ? context.effective_emphasis
        : kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT ? context.effective_superscript
        : kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT   ? context.effective_subscript
                                                      : context.effective_strike;
    return mark.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE;
}

litryn_result litryn_edit_format_projection_scopes(
    const litryn_authored_paragraph_text_request *r,
    const litryn_authored_profile_projection *projection, litryn_edit_format_scope *scopes,
    litryn_authored_edit_measurement *work, litryn_authored_edit_capability *capability)
{
    for (size_t i = 0; i < litryn_authored_profile_projection_context_count(projection); ++i)
    {
        litryn_authored_profile_context scope;
        litryn_result status = litryn_authored_profile_projection_context(projection, i, &scope);
        ++work->profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH)
        {
            scopes[i] = (litryn_edit_format_scope){0};
            continue;
        }
        if (scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
        {
            /* A \\block or \\format around the whole selection is its container: new wrappers
             * go inside its body. One that the selection crosses is a structure boundary. A
             * container wholly beside it (a table's row or cell, a list item, a caption), as a row
             * beside its caption in a window no separator parts them, is a neighbour. */
            const size_t from = r->selection.start, to = from + r->selection.length;
            litryn_authored_construct_info construct;
            if (scope.has_open_origin && scope.has_close_origin &&
                !scope.open_origin.source_entry && !scope.close_origin.source_entry &&
                (to <= scope.open_origin.start ||
                 from >= scope.close_origin.start + scope.close_origin.length) &&
                litryn_authored_result_construct(r->result, scope.owner, &construct) == LITRYN_OK &&
                (construct.core_form == LITRYN_AUTHORED_CORE_ROW ||
                 construct.core_form == LITRYN_AUTHORED_CORE_CELL ||
                 construct.core_form == LITRYN_AUTHORED_CORE_ITEM ||
                 construct.core_form == LITRYN_AUTHORED_CORE_CAPTION))
            {
                ++work->authored_records_inspected;
                scopes[i] = (litryn_edit_format_scope){0};
                continue;
            }
            if (!scope.has_open_origin || !scope.has_close_origin ||
                from < scope.open_origin.start + scope.open_origin.length ||
                to > scope.close_origin.start)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                return LITRYN_OK;
            }
            /* A windowed projection's text container around the selection, apart from a \block
             * or a \format: no paragraph break goes inside it. */
            const litryn_authored_core_form core =
                litryn_authored_result_construct(r->result, scope.owner, &construct) == LITRYN_OK
                    ? construct.core_form
                    : LITRYN_AUTHORED_CORE_NONE;
            ++work->authored_records_inspected;
            scopes[i] = (litryn_edit_format_scope){
                .container =
                    core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_LIST ||
                    core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_FIGURE ||
                    core == LITRYN_AUTHORED_CORE_CAPTION || core == LITRYN_AUTHORED_CORE_TABLE ||
                    core == LITRYN_AUTHORED_CORE_ROW || core == LITRYN_AUTHORED_CORE_CELL};
            continue;
        }
        const unsigned char *opening;
        size_t length;
        status = litryn_edit_fixed_scope_header(r, scope, &opening, &length, work, capability);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        const litryn_authored_wrapper_kind scope_mark =
            scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STRONG ? LITRYN_AUTHORED_WRAPPER_STRONG
            : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_EMPHASIS
                ? LITRYN_AUTHORED_WRAPPER_EMPHASIS
            : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUPERSCRIPT
                ? LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT
            : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_SUBSCRIPT
                ? LITRYN_AUTHORED_WRAPPER_SUBSCRIPT
                : LITRYN_AUTHORED_WRAPPER_STRIKE;
        scopes[i] = (litryn_edit_format_scope){
            .start = scope.whole_origin.start,
            .open_end = scope.open_origin.start + scope.open_origin.length,
            .close = scope.close_origin.start,
            .end = scope.close_origin.start + scope.close_origin.length,
            .kind = scope_mark};
        (void)litryn_authored_wrapper_description(scope_mark, &scopes[i].spelling);
    }
    return LITRYN_OK;
}

static litryn_result plan_inline_format(litryn_allocator allocator,
                                        litryn_authored_wrapper_kind kind,
                                        const litryn_authored_inline_format_request *request,
                                        litryn_authored_text_edit_plan **out_plan,
                                        litryn_authored_edit_disposition *out_disposition,
                                        litryn_authored_edit_capability *out_capability,
                                        litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_wrapper_facts shape;
    if (!litryn_allocator_is_valid(allocator) || request == NULL ||
        !litryn_authored_wrapper_description(kind, &shape) || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        request->state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF ||
        request->state > LITRYN_AUTHORED_EDIT_WRAPPER_ON ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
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
    litryn_edit_text_context text = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_edit_format_scope local_scopes[8];
    litryn_edit_format_scope *scopes = local_scopes;
    size_t count = 0;
    size_t scope_bytes = 0;
    size_t payload_bytes = 0;
    unsigned char local_payload[256];
    unsigned char *payload = local_payload;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    const litryn_authored_text_edit_request text_request = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = request->text,
        .selection = request->selection};
    status = litryn_edit_find_text_context(&text_request, allocator, &text, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    size_t start = request->selection.start;
    size_t end;
    if (!litryn_edit_selection_valid(&text, request->selection) || request->selection.length == 0 ||
        !litryn_edit_add_size(start, request->selection.length, &end) ||
        !supported_selection(&text, start, end))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    status = scope_path(request, &text, scopes, 8, &count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (count > 8)
    {
        if (count > SIZE_MAX / sizeof(*scopes))
        {
            status = LITRYN_ERROR_OVERFLOW;
            goto done;
        }
        scope_bytes = count * sizeof(*scopes);
        status = litryn_edit_allocate_counted(
            allocator, scope_bytes, alignof(litryn_edit_format_scope), (void **)&scopes, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        status = scope_path(request, &text, scopes, count, &count, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    if (count != 0 && !clean_scope(request->syntax, scopes[count - 1].entry, &work))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    size_t affected = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (scopes[i].kind == kind)
        {
            affected = i + 1;
        }
    }
    const bool enable = request->state == LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    /* A prose script holds no other (LANGUAGE_12 §12): a subscript is not made in a superscript,
     * nor the reverse. */
    for (size_t i = 0; enable && !affected && i < count; ++i)
    {
        if ((kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT ||
             kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT) &&
            (scopes[i].kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT ||
             scopes[i].kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    const litryn_syntax_record *paragraph =
        litryn_syntax_record_at(request->syntax, text.paragraph_entry);
    const size_t paragraph_length = paragraph->as.node.length;
    const litryn_authored_plan_basis basis = {.source = request->source,
                                              .source_id = request->source_id,
                                              .expected_revision = request->expected_revision,
                                              .expected_length = request->expected_length};
    if (enable == (affected != 0))
    {
        status = litryn_authored_plan_batch(
            allocator, basis, NULL, 0, start, end, start, end - start,
            request->selection.start_affinity, request->selection.end_affinity,
            LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, &plan,
            &disposition, &capability, &work);
        goto publish;
    }
    litryn_authored_plan_edit edits[2] = {
        {.start = start, .insert = shape.opening, .insert_length = shape.opening_length},
        {.start = end, .insert = (const unsigned char *)"}", .insert_length = 1}};
    if (!enable)
    {
        /* At most two boundary payloads, bounded by twice the scope depth and
         * header sizes. Retained Text and all outside siblings stay in place. */
        size_t capacity = 0;
        for (size_t i = 0; i < affected; ++i)
        {
            size_t n = scopes[i].spelling.opening_length + 1;
            if (!litryn_edit_add_size(capacity, n, &capacity) ||
                !litryn_edit_add_size(capacity, n, &capacity))
            {
                status = LITRYN_ERROR_OVERFLOW;
                goto done;
            }
        }
        if (capacity > sizeof(local_payload))
        {
            payload_bytes = capacity;
            status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&payload, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        litryn_edit_format_split_boundary(scopes, count, kind, start, true, payload, &edits[0]);
        litryn_edit_format_split_boundary(scopes, count, kind, end, false,
                                          payload + edits[0].insert_length, &edits[1]);
    }
    bool shielded = false;
    size_t selected_shield = 0;
    for (size_t i = 0; i < 2; ++i)
    {
        bool terminate;
        status = litryn_edit_command_join(request->source, request->syntax, edits, 2, i, &terminate,
                                          &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (terminate)
        {
            if (edits[i].insert_length != 0)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            edits[i].insert = (const unsigned char *)"{}";
            edits[i].insert_length = 2;
            shielded = true;
            selected_shield += i == 1 ? 2u : 0u;
        }
    }
    bool comment_shields[2] = {false, false};
    for (size_t i = 0; i < 2; ++i)
    {
        status = litryn_edit_comment_join(request->source, request->syntax, edits, 2, i,
                                          &comment_shields[i], &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (comment_shields[i])
        {
            edits[i].insert = (const unsigned char *)"\\";
            edits[i].insert_length = 1;
            shielded = true;
        }
    }
    status = format_boundaries(request, edits, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    size_t post_start;
    size_t post_length;
    if (!litryn_edit_add_size(start - edits[0].delete_length, edits[0].insert_length,
                              &post_start) ||
        !litryn_edit_add_size(end - start, selected_shield, &post_length))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    if (comment_shields[0])
    {
        --post_start;
        ++post_length;
    }
    status = litryn_authored_plan_batch(
        allocator, basis, edits, 2, edits[0].start, edits[1].start + edits[1].delete_length,
        post_start, post_length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    /* Existing proof is deliberately still word/compact-wrapper only. Scope
     * splitting and new fragment shapes use the ordinary canonical fallback. */
    const bool compact = count == 1 && scopes[0].kind == kind && start == scopes[0].open_end &&
                         end == scopes[0].close;
    if (disposition == LITRYN_AUTHORED_EDIT_PREPARED && !shielded &&
        litryn_edit_selected_word(&text, start, end) &&
        ((enable && count == 0) || (!enable && compact)))
    {
        litryn_authored_plan_draft *draft = litryn_authored_plan_draft_get(plan);
        draft->wrapper_result = request->result;
        draft->wrapper =
            (litryn_authored_wrapper_proof){.syntax_identity = request->syntax,
                                            .publication = request->syntax->publication,
                                            .text = request->text,
                                            .paragraph = {.source_entry = 0,
                                                          .start = text.paragraph_start,
                                                          .length = paragraph_length},
                                            .state = request->state,
                                            .kind = kind,
                                            .selection = request->selection};
        memcpy(draft->wrapper.opening, shape.opening, shape.opening_length);
    }
publish:
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *out_plan = plan;
        plan = NULL;
        *out_disposition = disposition;
        *out_capability = capability;
        if (out_measurement != NULL)
        {
            *out_measurement = work;
        }
    }
done:
    litryn_authored_text_edit_plan_destroy(plan);
    if (scopes != local_scopes)
    {
        litryn_deallocate(allocator, scopes, scope_bytes, alignof(litryn_edit_format_scope));
    }
    if (payload != local_payload)
    {
        litryn_deallocate(allocator, payload, payload_bytes, 1);
    }
    litryn_edit_destroy_text_context(allocator, &text);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_strong_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_inline_format(allocator, LITRYN_AUTHORED_WRAPPER_STRONG, request, out_plan,
                              out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_emphasis_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_inline_format(allocator, LITRYN_AUTHORED_WRAPPER_EMPHASIS, request, out_plan,
                              out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_strike_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_inline_format(allocator, LITRYN_AUTHORED_WRAPPER_STRIKE, request, out_plan,
                              out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_superscript_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_inline_format(allocator, LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT, request, out_plan,
                              out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_subscript_plan_create(
    litryn_allocator allocator, const litryn_authored_inline_format_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_inline_format(allocator, LITRYN_AUTHORED_WRAPPER_SUBSCRIPT, request, out_plan,
                              out_disposition, out_capability, out_measurement);
}
