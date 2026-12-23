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

bool litryn_edit_format_split_supported(const litryn_edit_format_scope *scopes, size_t count,
                                        litryn_authored_wrapper_kind kind, size_t position,
                                        bool left)
{
    size_t affected = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (litryn_edit_format_marks(&scopes[i], kind))
        {
            affected = i + 1;
        }
    }
    /* As litryn_edit_format_split_boundary: the scopes ending at the range's end, innermost
     * first, are not reopened after it. */
    size_t empty = 0;
    for (size_t edge = position; !left && empty < affected && scopes[empty].close == edge;)
    {
        edge = scopes[empty].end;
        ++empty;
    }
    for (size_t i = empty; i < affected; ++i)
    {
        if (scopes[i].spelling.opening == NULL)
        {
            return false;
        }
    }
    return true;
}

/* One scope-boundary operation for retained prefix/suffix and filtered selected
 * content. Payload capacity is proved from twice the current canonical path. The
 * path is one litryn_edit_format_split_supported admits. */
void litryn_edit_format_split_boundary(const litryn_edit_format_scope *scopes, size_t count,
                                       litryn_authored_wrapper_kind kind, size_t position,
                                       bool left, unsigned char *payload,
                                       litryn_authored_plan_edit *edit)
{
    size_t affected = 0;
    for (size_t i = 0; i < count; ++i)
    {
        if (litryn_edit_format_marks(&scopes[i], kind))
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
            if (!litryn_edit_format_marks(&scopes[i], kind))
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
            if (!litryn_edit_format_marks(&scopes[i], kind))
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

litryn_result litryn_edit_format_part_code(const litryn_authored_paragraph_text_request *r,
                                           const litryn_authored_profile_piece *code,
                                           unsigned char *payload, size_t *used,
                                           litryn_authored_plan_edit *edit,
                                           litryn_authored_edit_measurement *work)
{
    if (!code)
    {
        return LITRYN_OK;
    }
    const size_t closer = code->end - code->text_end;
    const size_t opener = code->text_start - code->start;
    unsigned char *const at = payload + *used;
    litryn_result status =
        litryn_source_copy(r->source, r->expected_revision, code->text_end, closer, at);
    if (edit->insert_length)
    {
        memmove(at + closer, edit->insert, edit->insert_length);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_source_copy(r->source, r->expected_revision, code->start, opener,
                                    at + closer + edit->insert_length);
    }
    work->source_bytes_copied += closer + opener;
    edit->insert = at;
    edit->insert_length += closer + opener;
    *used += edit->insert_length;
    return status;
}

/* Whether `length` bytes at `a` and at `b` are the same. */
static litryn_result same_bytes(const litryn_authored_paragraph_text_request *r, size_t a, size_t b,
                                size_t length, bool *same, litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && *same && i < length; ++i)
    {
        unsigned char byte[2];
        status = litryn_edit_source_byte(r->source, r->expected_revision, a + i, &byte[0], work);
        if (status == LITRYN_OK)
        {
            status =
                litryn_edit_source_byte(r->source, r->expected_revision, b + i, &byte[1], work);
        }
        *same = status == LITRYN_OK && byte[0] == byte[1];
    }
    return status;
}

litryn_result litryn_edit_format_rejoin_code(const litryn_authored_paragraph_text_request *r,
                                             const litryn_authored_profile_projection *projection,
                                             litryn_authored_plan_edit *edit,
                                             litryn_authored_edit_measurement *work)
{
    if (edit->insert_length || !edit->delete_length)
    {
        return LITRYN_OK;
    }
    const size_t from = edit->start, to = from + edit->delete_length;
    litryn_authored_profile_piece code[2];
    bool found[2] = {false, false};
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(projection); ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_profile_piece piece = {0};
        litryn_result status = litryn_authored_profile_projection_event(projection, i, &event);
        ++work->profile_events_inspected;
        if (status == LITRYN_OK && event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            status = litryn_authored_profile_projection_piece(projection, i, &piece);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t side = 0; side < 2 && piece.text_start < piece.text_end; ++side)
        {
            if (side ? piece.start == to : piece.end == from)
            {
                code[side] = piece;
                found[side] = true;
            }
        }
    }
    if (!found[0] || !found[1])
    {
        return LITRYN_OK;
    }
    const size_t opener = code[1].text_start - code[1].start;
    const size_t closer = code[1].end - code[1].text_end;
    bool same =
        code[0].text_start - code[0].start == opener && code[0].end - code[0].text_end == closer;
    litryn_result status = same_bytes(r, code[0].start, code[1].start, opener, &same, work);
    if (status == LITRYN_OK)
    {
        status = same_bytes(r, code[0].text_end, code[1].text_end, closer, &same, work);
    }
    unsigned char delimiter = 0, last = 0;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_source_byte(r->source, r->expected_revision, code[1].text_start - 1,
                                         &delimiter, work);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_source_byte(r->source, r->expected_revision, code[0].text_end - 1,
                                         &last, work);
    }
    const size_t ends[2] = {r->selection.start, r->selection.start + r->selection.length};
    for (size_t side = 0; side < 2; ++side)
    {
        same &= ends[side] <= code[0].text_end || ends[side] >= code[1].text_start;
    }
    if (status == LITRYN_OK && same && (delimiter == '{' || (last != ']' && last != '=')))
    {
        *edit = (litryn_authored_plan_edit){.start = code[0].text_end,
                                            .delete_length = code[1].text_start - code[0].text_end};
    }
    return status;
}

bool litryn_edit_format_effective(litryn_authored_profile_context context,
                                  litryn_authored_wrapper_kind kind)
{
    const litryn_authored_profile_mark mark =
        kind == LITRYN_AUTHORED_WRAPPER_STRONG        ? context.effective_strong
        : kind == LITRYN_AUTHORED_WRAPPER_EMPHASIS    ? context.effective_emphasis
        : kind == LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT ? context.effective_superscript
        : kind == LITRYN_AUTHORED_WRAPPER_SUBSCRIPT   ? context.effective_subscript
        : kind == LITRYN_AUTHORED_WRAPPER_UNDERLINE   ? context.effective_underline
                                                      : context.effective_strike;
    return mark.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE;
}

litryn_result
litryn_edit_format_projection_scopes(const litryn_authored_paragraph_text_request *r,
                                     const litryn_authored_profile_projection *projection,
                                     bool spans, bool crossing, litryn_edit_format_scope *scopes,
                                     litryn_authored_edit_measurement *work,
                                     litryn_authored_edit_capability *capability)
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
        if (spans)
        {
            status = litryn_edit_span_scope_header(r, scope, &span, &header_end, &link, work,
                                                   capability);
            if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return status;
            }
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
            /* One the range crosses, where the planner may cross it: its delimiters' places, no
             * spelling, so a boundary that would write it again refuses and one at its own edge
             * keeps it (litryn_edit_format_split_supported). */
            if (crossing && scope.has_open_origin && scope.has_close_origin &&
                !scope.open_origin.source_entry && !scope.close_origin.source_entry)
            {
                scopes[i] = (litryn_edit_format_scope){
                    .start = scope.whole_origin.start,
                    .open_end = scope.open_origin.start + scope.open_origin.length,
                    .close = scope.close_origin.start,
                    .end = scope.close_origin.start + scope.close_origin.length};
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
            .end = scope.close_origin.start + scope.close_origin.length,
            .kind = scope_mark};
        (void)litryn_authored_wrapper_description(scope_mark, &scopes[i].spelling);
    }
    return LITRYN_OK;
}
