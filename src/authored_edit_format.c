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

/* Whitespace joined to whitespace would merge into one space, and a `^` or `_` joined to a `{`
 * would make a prose script of the group (LANGUAGE §12). A hyphen joined to a hyphen is text
 * except as a comment's opener at a line's start, which the comment checks find. */
bool litryn_edit_format_joined_punctuation(unsigned char left, unsigned char right)
{
    return (litryn_edit_format_whitespace(left) && litryn_edit_format_whitespace(right)) ||
           ((left == '^' || left == '_') && right == '{');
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

litryn_result litryn_edit_format_code_parts(const litryn_authored_paragraph_text_request *r,
                                            const litryn_authored_profile_piece *code, size_t at,
                                            bool *out, litryn_authored_edit_measurement *work)
{
    *out = false;
    if (at <= code->text_start || at >= code->text_end || code->text_start <= code->start)
    {
        return LITRYN_OK;
    }
    unsigned char byte[3];
    litryn_result status = litryn_edit_source_byte(r->source, r->expected_revision,
                                                   code->text_start - 1, &byte[0], work);
    status = status == LITRYN_OK
                 ? litryn_edit_source_byte(r->source, r->expected_revision, at - 1, &byte[1], work)
                 : status;
    status = status == LITRYN_OK
                 ? litryn_edit_source_byte(r->source, r->expected_revision, at, &byte[2], work)
                 : status;
    if (status != LITRYN_OK || byte[1] == '\n' || byte[1] == '\r' || byte[2] == '\n' ||
        byte[2] == '\r')
    {
        return status;
    }
    if (byte[0] != '{')
    {
        /* A group's closer is `]`, its level's `=` and `]`: text ending in the closer's own start
         * would close it early. */
        size_t i = at;
        unsigned char last = byte[1];
        while (last == '=' && i > code->text_start + 1 && status == LITRYN_OK)
        {
            --i;
            status = litryn_edit_source_byte(r->source, r->expected_revision, i - 1, &last, work);
        }
        *out = status == LITRYN_OK && last != ']';
        return status;
    }
    size_t depth = 0;
    for (size_t i = code->text_start; status == LITRYN_OK && i < at; ++i)
    {
        unsigned char c = 0;
        status = litryn_edit_source_byte(r->source, r->expected_revision, i, &c, work);
        if (c == '}' && !depth)
        {
            return status;
        }
        depth += c == '{' ? 1 : 0;
        depth -= c == '}' ? 1 : 0;
    }
    *out = status == LITRYN_OK && !depth;
    return status;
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
        bool span = false, link = false;
        size_t header_end = 0;
        status =
            litryn_edit_span_scope_header(r, scope, &span, &header_end, &link, work, capability);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        if (span)
        {
            scopes[i] = (litryn_edit_format_scope){
                .start = scope.whole_origin.start,
                .open_end = header_end,
                .close = scope.close_origin.start,
                .end = scope.close_origin.start + 1,
                .spelling = {.opening_length = header_end - scope.whole_origin.start},
                .container = link,
                .source_header = true};
            continue;
        }
        if (scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
        {
            /* A \\block or \\format around the whole selection is its container: new wrappers
             * go inside its body. One that the selection crosses is a structure boundary. One
             * wholly beside it is a neighbour: a `\\format` before or after the selection in its
             * paragraph, a table's row or cell, a list item or a caption (a row beside its caption
             * in a window no separator parts them). */
            const size_t from = r->selection.start, to = from + r->selection.length;
            litryn_authored_construct_info construct;
            if (scope.has_open_origin && scope.has_close_origin &&
                !scope.open_origin.source_entry && !scope.close_origin.source_entry &&
                (to <= scope.open_origin.start ||
                 from >= scope.close_origin.start + scope.close_origin.length))
            {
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
            scopes[i] =
                (litryn_edit_format_scope){.container = litryn_authored_text_container(core)};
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
            : scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_UNDERLINE
                ? LITRYN_AUTHORED_WRAPPER_UNDERLINE
                : LITRYN_AUTHORED_WRAPPER_STRIKE;
        scopes[i] = (litryn_edit_format_scope){
            .start = scope.whole_origin.start,
            .open_end = scope.open_origin.start + scope.open_origin.length,
            .close = scope.close_origin.start,
            .end = scope.close_origin.start + scope.close_origin.length};
        (void)litryn_authored_wrapper_description(scope_mark, &scopes[i].spelling);
    }
    return LITRYN_OK;
}
