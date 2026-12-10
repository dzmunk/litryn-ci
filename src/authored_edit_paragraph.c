#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_structure.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "syntax_internal.h"
#include <string.h>

/* A paragraph break at a caret or over a Text's selection inside a paragraph, a break at a
 * caret routed among the paragraph's direct Text and its fixed scopes, and the join of two
 * neighbouring paragraphs: the stages litryn_authored_content_structure_plan_create plans BREAK,
 * DELETE_BACKWARD and DELETE_FORWARD through. */
typedef struct split_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_edit_selection selection;
    litryn_authored_edit_line_ending line_ending;
} split_request;

typedef struct join_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle left;
    litryn_authored_handle right;
    /* The Text at the seam on each side, for a paragraph whose \\block or \\quote holds several
     * paragraphs: the join takes the one at the seam. */
    litryn_authored_handle seam[2];
    bool forward; /* Delete at the left paragraph's end; else Backspace at the right's start. */
} join_request;

typedef struct break_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle paragraph;
    litryn_authored_handle text;
    litryn_authored_edit_selection caret;
    litryn_authored_edit_line_ending line_ending;
} break_request;

/* The caller (paragraph_break_plan) validates the request's exact source/result association,
 * acquires paragraph with litryn_edit_find_scoped_paragraph_context, selected_index with
 * litryn_edit_paragraph_children, and text with litryn_edit_find_scoped_text_context for the
 * same Paragraph/Text request. These caller-owned contexts are borrowed only during this
 * synchronous operation; no mutation/publication intervenes. The caller's classification does
 * not replace split-specific selection, nonempty-side, trivia or shielding checks here.
 * The finalizer copies the payload; the returned plan borrows no context data. */
static litryn_result plan_ordinary_split_from_context(
    litryn_allocator allocator, const split_request *request,
    const litryn_edit_paragraph_context *paragraph, const litryn_edit_text_context *text,
    size_t selected_index, litryn_authored_edit_measurement measurement,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    const unsigned char *separator;
    unsigned char *candidate = NULL;
    size_t separator_length;
    size_t capacity = 0;
    size_t at = 0;
    litryn_edit_split_analysis analysis = {0};
    litryn_result status = LITRYN_OK;
    if (text->paragraph_entry != paragraph->syntax_entry)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    litryn_edit_analyze_text_split(text, request->selection, selected_index,
                                   paragraph->info.child_count, &analysis, &capability);
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_edit_line_ending_bytes(request->line_ending, &separator, &separator_length);
    capacity = separator_length + 1;
    status =
        litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&candidate, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    memcpy(candidate, separator, separator_length);
    at = separator_length;
    {
        /* The text after the split starts a line: when it starts with `--`, which would open a
         * comment there, a backslash before it makes it `\\--`, the same two hyphens. Its bytes
         * are in the Text already read; a pair across the Text's end is not text. */
        const size_t after = analysis.selection_end;
        if (after >= text->start && after + 2 <= text->end &&
            text->bytes[after - text->start] == '-' && text->bytes[after - text->start + 1] == '-')
        {
            candidate[at++] = '\\';
        }
    }
    /* The caret goes where the new paragraph's text starts: past the whitespace and comment
     * lines the separator leaves at its start, which read nothing there (EDITING "Normalization"),
     * up to what follows them. */
    size_t resume = analysis.selection_end;
    for (size_t comment_end = 1; comment_end != 0 && comment_end != SIZE_MAX && resume < text->end;)
    {
        while (resume < text->end && (text->bytes[resume - text->start] == ' ' ||
                                      text->bytes[resume - text->start] == '\t' ||
                                      text->bytes[resume - text->start] == '\r' ||
                                      text->bytes[resume - text->start] == '\n'))
        {
            ++resume;
            ++measurement.context_bytes_inspected;
        }
        comment_end = 0;
        status = resume < text->end ? litryn_edit_comment_opening(request->syntax, resume,
                                                                  &comment_end, &measurement)
                                    : LITRYN_OK;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        resume = comment_end != 0 && comment_end != SIZE_MAX ? comment_end : resume;
    }
    if (resume > text->end)
    {
        resume = text->end;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){.source = request->source,
                                     .source_id = request->source_id,
                                     .expected_revision = request->expected_revision,
                                     .expected_length = request->expected_length},
        analysis.selection_start, analysis.selection_end, candidate, at,
        resume == analysis.selection_end ? separator_length
                                         : at + (resume - analysis.selection_end),
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, measurement, out_plan, out_disposition, out_capability,
        out_measurement);
done:
    if (candidate != NULL)
    {
        litryn_deallocate(allocator, candidate, capacity, 1);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    }
    return LITRYN_OK;
}

/* The scopes a paragraph break at a seam splits (LANGUAGE §12: a blank line inside an inline
 * body is an error): every span and fixed scope from `index` outwards up to the first other scope
 * (a \\block's body holds paragraphs) or the paragraph, closed before the separator and reopened
 * after it, as a selection's Enter closes them. With none, *count is 0 and the separator goes
 * where the seam is. With `payload`, writes their openings, outer first, into its `*openings`
 * bytes. */
static litryn_result span_split(const litryn_authored_paragraph_text_request *request,
                                const litryn_authored_formatted_text *formatted, size_t index,
                                size_t *count, size_t *openings, unsigned char *payload,
                                litryn_authored_edit_measurement *work,
                                litryn_authored_edit_capability *capability)
{
    size_t depth = 0;
    if (!payload)
    {
        *count = *openings = 0;
        for (size_t at = index, n = 0; at != formatted->block.root_context;)
        {
            litryn_authored_profile_context scope;
            litryn_result status =
                litryn_authored_profile_projection_context(formatted->projection, at, &scope);
            ++work->profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            bool span = false;
            size_t header_end = 0;
            status = litryn_edit_span_scope_header(request, scope, &span, &header_end, NULL, work,
                                                   capability);
            if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return status;
            }
            if (!span)
            {
                const unsigned char *opening;
                size_t length;
                litryn_authored_edit_capability fixed = LITRYN_AUTHORED_EDIT_CAPABLE;
                status =
                    litryn_edit_fixed_scope_header(request, scope, &opening, &length, work, &fixed);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (fixed != LITRYN_AUTHORED_EDIT_CAPABLE)
                {
                    /* A formatting command whose header the planner cannot copy refuses; any
                     * other scope holds paragraphs or is its text's one paragraph. */
                    if (scope.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
                    {
                        *capability = fixed;
                        return LITRYN_OK;
                    }
                    break;
                }
            }
            depth = ++n;
            if (scope.parent >= at)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            at = scope.parent;
        }
        *count = depth;
    }
    else
    {
        depth = *count;
    }
    size_t end = *openings;
    for (size_t at = index, n = 0; n < depth; ++n)
    {
        litryn_authored_profile_context scope;
        litryn_result status =
            litryn_authored_profile_projection_context(formatted->projection, at, &scope);
        ++work->profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool span = false;
        size_t header_end = 0;
        status = litryn_edit_span_scope_header(request, scope, &span, &header_end, NULL, work,
                                               capability);
        const unsigned char *opening = NULL;
        size_t length = span ? header_end - scope.whole_origin.start : 0;
        if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE && !span)
        {
            status =
                litryn_edit_fixed_scope_header(request, scope, &opening, &length, work, capability);
        }
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        if (!payload)
        {
            if (!litryn_edit_add_size(*openings, length, openings))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
        else if (length > end)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else
        {
            /* Inner first: each opening goes before the ones already written. */
            end -= length;
            if (span)
            {
                status = litryn_source_copy(request->source, request->expected_revision,
                                            scope.whole_origin.start, length, payload + end);
                work->source_bytes_copied += length;
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            else
            {
                memcpy(payload + end, opening, length);
            }
        }
        at = scope.parent;
    }
    return payload && end != 0 ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

/* Fixed scopes are source envelopes, never independently split Paragraphs. */
static litryn_result plan_formatted_break(litryn_allocator allocator, const break_request *request,
                                          const litryn_authored_content_scope *content_scope,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_paragraph_text_request association = {request->source,
                                                                request->syntax,
                                                                request->result,
                                                                request->source_id,
                                                                request->expected_revision,
                                                                request->expected_length,
                                                                request->paragraph,
                                                                request->text,
                                                                request->caret,
                                                                NULL,
                                                                0};
    litryn_authored_formatted_text formatted = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_edit_text_context text = {0};
    unsigned char *payload = NULL;
    size_t capacity = 0;
    litryn_result status = litryn_edit_scoped_formatted_text_query(
        allocator, &association, content_scope, &formatted, &capability, &work);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const litryn_authored_text_edit_request text_request = {request->source,
                                                            request->syntax,
                                                            request->result,
                                                            request->source_id,
                                                            request->expected_revision,
                                                            request->expected_length,
                                                            LITRYN_AUTHORED_EDIT_TEXT,
                                                            request->text,
                                                            request->caret,
                                                            NULL,
                                                            0,
                                                            request->line_ending,
                                                            NULL,
                                                            {0}};
    status = litryn_edit_find_scoped_text_context(&text_request, allocator, content_scope, &text,
                                                  &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (!litryn_edit_selection_valid(&text, request->caret))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    const size_t caret = request->caret.start;
    if (caret == formatted.visible_start || caret == formatted.visible_end)
    {
        /* A paragraph's edge: its own Enter (litryn_authored_content_structure_plan_create). */
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    /* Keep the established split-specific scalar/atom, nonempty-side and
     * whitespace/hazard validation. Siblings supply both outer sides here. */
    litryn_edit_split_analysis analysis;
    litryn_edit_analyze_text_split(&text, request->caret, 1, 3, &analysis, &capability);
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* Presentation ownership survives the inserted separator. Only source text
     * newly exposed at a physical line start needs the existing escape proof. */
    size_t seam = caret;
    size_t index = formatted.context;
    /* Whole edge scopes stay solely on their populated side. */
    while (index != formatted.block.root_context)
    {
        litryn_authored_profile_context scope;
        status = litryn_authored_profile_projection_context(formatted.projection, index, &scope);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (seam != scope.open_origin.start + scope.open_origin.length &&
            seam != scope.close_origin.start)
        {
            break;
        }
        /* A span at the seam (its header after a comment-free line) moves it as a fixed scope. */
        bool span = false;
        size_t header_end = 0;
        status = litryn_edit_span_scope_header(&association, scope, &span, &header_end, NULL, &work,
                                               &capability);
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && !span)
        {
            const unsigned char *opening;
            size_t length;
            status = litryn_edit_fixed_scope_header(&association, scope, &opening, &length, &work,
                                                    &capability);
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (seam == scope.open_origin.start + scope.open_origin.length)
        {
            seam = scope.whole_origin.start;
        }
        else if (seam == scope.close_origin.start)
        {
            seam = scope.whole_origin.start + scope.whole_origin.length;
        }
        else
        {
            break;
        }
        index = scope.parent;
    }
    /* A span holding the seam is closed before the separator and reopened after it, with the
     * scopes inside it; the scopes outside it hold the separator, as without a span. */
    size_t split = 0, openings = 0;
    status =
        span_split(&association, &formatted, index, &split, &openings, NULL, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_line_ending_bytes(request->line_ending, &separator, &separator_length);
    if (!litryn_edit_add_size(split, separator_length, &capacity) ||
        !litryn_edit_add_size(capacity, openings, &capacity))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    memset(payload, '}', split);
    memcpy(payload + split, separator, separator_length);
    status = span_split(&association, &formatted, index, &split, &openings,
                        payload + split + separator_length, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    size_t at = capacity;
    size_t post_offset = capacity;
    if (seam < caret)
    {
        post_offset += caret - seam;
    }
    else if (seam == caret)
    {
        /* Past the spaces the new paragraph starts with, which show nothing, to what follows. */
        size_t past = caret;
        while (past < text.end &&
               (text.bytes[past - text.start] == ' ' || text.bytes[past - text.start] == '\t'))
        {
            ++past;
        }
        post_offset += past - caret;
    }
    else if (seam > caret)
    {
        /* First right-side visible content, skipping only the scopes already
         * proved above. No nearest-position relocation in the host. */
        size_t right = SIZE_MAX;
        for (size_t i = 0; i < formatted.block.event_count; ++i)
        {
            litryn_authored_profile_event event;
            litryn_authored_text_fragment fragment;
            status = litryn_authored_profile_projection_event(
                formatted.projection, formatted.block.first_event + i, &event);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
            {
                continue;
            }
            status = litryn_authored_profile_projection_fragment(
                formatted.projection, formatted.block.first_event + i, &fragment);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
            {
                continue;
            }
            size_t start = fragment.origin.start + event.suppressed_prefix;
            if (start < seam || fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
            {
                continue;
            }
            const litryn_authored_text_edit_request next_request = {request->source,
                                                                    request->syntax,
                                                                    request->result,
                                                                    request->source_id,
                                                                    request->expected_revision,
                                                                    request->expected_length,
                                                                    LITRYN_AUTHORED_EDIT_TEXT,
                                                                    event.owner,
                                                                    {0},
                                                                    NULL,
                                                                    0,
                                                                    request->line_ending,
                                                                    NULL,
                                                                    {0}};
            litryn_edit_text_context next = {0};
            status = litryn_edit_find_scoped_text_context(&next_request, allocator, content_scope,
                                                          &next, &work, &capability);
            if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                if (!litryn_edit_utf8_well_formed(next.bytes, next.end - next.start))
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT;
                }
                if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
                {
                    const size_t limit =
                        fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
                    while (start < limit && next.bytes[start - next.start] == ' ')
                    {
                        ++start;
                        ++work.context_bytes_inspected;
                    }
                    if (start == limit)
                    {
                        litryn_edit_destroy_text_context(allocator, &next);
                        continue;
                    }
                }
            }
            litryn_edit_destroy_text_context(allocator, &next);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            right = start;
            break;
        }
        if (right == SIZE_MAX)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        post_offset += right - seam;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        seam, seam, payload, at, post_offset, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
done:
    if (payload != NULL)
    {
        litryn_deallocate(allocator, payload, capacity, 1);
    }
    litryn_edit_destroy_text_context(allocator, &text);
    litryn_authored_profile_projection_destroy(formatted.projection);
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

/* Where a paragraph of a block's body that is not the body's first (`start`) or last begins or
 * ends, when its source paragraph holds the whole block: the start of the line its text starts
 * on, after the indent (a wrapper's header there included), or the end of the line its text ends
 * on, before trailing spaces (a wrapper's closing there included), when a blank line within
 * `[low, high)` parts it from its neighbour. SIZE_MAX when none does: the block's edge. */
static litryn_result inner_paragraph_edge(const litryn_authored_text_edit_request *r, size_t low,
                                          size_t high, size_t at, bool start, size_t *out,
                                          litryn_authored_edit_measurement *work)
{
    *out = SIZE_MAX;
    size_t edge = at, lines = 0;
    litryn_result status = LITRYN_OK;
    if (start)
    {
        size_t p = at;
        for (; status == LITRYN_OK && p > low; --p)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(r->source, r->expected_revision, p - 1, &byte, work);
            if (status != LITRYN_OK || byte == '\n' || byte == '\r')
            {
                break;
            }
            if (byte != ' ' && byte != '\t')
            {
                edge = p - 1;
            }
        }
        for (; status == LITRYN_OK && p > low && lines < 2; --p)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(r->source, r->expected_revision, p - 1, &byte, work);
            if (status != LITRYN_OK ||
                (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r'))
            {
                break;
            }
            if (byte == '\r' || byte == '\n')
            {
                unsigned char before = 0;
                if (byte == '\n' && p - 1 > low)
                {
                    status = litryn_edit_source_byte(r->source, r->expected_revision, p - 2,
                                                     &before, work);
                }
                p -= before == '\r';
                ++lines;
            }
        }
    }
    else
    {
        size_t p = at;
        for (; status == LITRYN_OK && p < high; ++p)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(r->source, r->expected_revision, p, &byte, work);
            if (status != LITRYN_OK || byte == '\n' || byte == '\r')
            {
                break;
            }
            if (byte != ' ' && byte != '\t')
            {
                edge = p + 1;
            }
        }
        for (; status == LITRYN_OK && p < high && lines < 2; ++p)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(r->source, r->expected_revision, p, &byte, work);
            if (status != LITRYN_OK ||
                (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r'))
            {
                break;
            }
            if (byte == '\r' || byte == '\n')
            {
                unsigned char next = 0;
                if (byte == '\r' && p + 1 < high)
                {
                    status = litryn_edit_source_byte(r->source, r->expected_revision, p + 1, &next,
                                                     work);
                }
                p += next == '\n';
                ++lines;
            }
        }
    }
    if (status == LITRYN_OK && lines == 2)
    {
        *out = edge;
    }
    return status;
}

/* The innermost \\block around `position` within a paragraph's syntax: where a new paragraph at
 * its start (`start`) or end goes so that it stays inside the block (LANGUAGE §6). SIZE_MAX
 * when no block holds the position. */
static litryn_result inner_block_edge(const litryn_syntax_tree *syntax, const litryn_source *source,
                                      litryn_u64 revision, size_t position, bool start, size_t *out,
                                      litryn_authored_edit_measurement *measurement)
{
    *out = SIZE_MAX;
    size_t entry;
    litryn_result status = litryn_edit_leaf_at(syntax, position, &entry, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (; entry != LITRYN_SYNTAX_NONE; entry = litryn_syntax_parent_entry(syntax, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        if (!record || record->type != LITRYN_SYNTAX_RECORD_NODE ||
            record->as.node.kind != LITRYN_SYNTAX_CONTENT)
        {
            continue;
        }
        const size_t owner = litryn_syntax_parent_entry(syntax, entry);
        const litryn_syntax_record *construct =
            owner == LITRYN_SYNTAX_NONE ? NULL : litryn_syntax_record_at(syntax, owner);
        if (!construct || construct->type != LITRYN_SYNTAX_RECORD_NODE ||
            construct->as.node.kind != LITRYN_SYNTAX_CONSTRUCT || construct->as.node.length < 7)
        {
            continue;
        }
        unsigned char head[7];
        status = litryn_source_copy(source, revision, litryn_edit_record_start(syntax, owner),
                                    sizeof(head), (char *)head);
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* A \\block or \\quote, named or not: its body holds paragraphs of its text's flow. */
        if (memcmp(head, "\\block(", 7) && memcmp(head, "\\block{", 7) &&
            memcmp(head, "\\quote(", 7) && memcmp(head, "\\quote{", 7))
        {
            continue;
        }
        const size_t content = litryn_edit_record_start(syntax, entry);
        *out = start ? content + 1 : content + record->as.node.length - 1;
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

/* A caret at its block's body's first text (`*start`) or last text, the block written in a source
 * paragraph beside other text: that body's own edge, `*edge` just inside its brace, else
 * SIZE_MAX. */
static litryn_result block_body_edge(const litryn_authored_text_edit_request *r, size_t at,
                                     size_t *edge, bool *start,
                                     litryn_authored_edit_measurement *work)
{
    *edge = SIZE_MAX;
    for (int side = 0; side < 2; ++side)
    {
        size_t inner = SIZE_MAX;
        litryn_result status =
            inner_block_edge(r->syntax, r->source, r->expected_revision,
                             side == 0 || !at ? at : at - 1, side == 0, &inner, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (inner == SIZE_MAX || (side == 0 ? inner > at : inner < at))
        {
            continue;
        }
        bool white = false, newline = false;
        status = litryn_edit_whitespace_source_range(r->source, r->expected_revision,
                                                     side == 0 ? inner : at, side == 0 ? at : inner,
                                                     false, &white, &newline, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (white)
        {
            *edge = inner;
            *start = side == 0;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether only whitespace stands in `text` between `from` and `to`. */
static bool spaces_only(const litryn_edit_text_context *text, size_t from, size_t to)
{
    if (from < text->start || to > text->end || from > to)
    {
        return false;
    }
    for (size_t at = from; at < to; ++at)
    {
        const unsigned char byte = text->bytes[at - text->start];
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
        {
            return false;
        }
    }
    return true;
}

/* Whether the paragraph's child `index` is a \\block, a \\quote or a heading. */
static litryn_result block_child(const litryn_authored_result *result,
                                 const litryn_edit_paragraph_context *paragraph, size_t index,
                                 bool *out, litryn_authored_edit_measurement *work)
{
    litryn_authored_handle child;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_child(result, paragraph->handle, index, &child);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(result, child, &info);
    }
    work->authored_records_inspected += 2;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(result, child, &construct);
    ++work->authored_records_inspected;
    *out = status == LITRYN_OK && construct.complete &&
           (construct.core_form == LITRYN_AUTHORED_CORE_BLOCK ||
            construct.core_form == LITRYN_AUTHORED_CORE_HEADING);
    return status;
}

static litryn_result caret_retained(litryn_authored_text_edit_plan *plan, size_t caret,
                                    litryn_authored_edit_affinity affinity);

/* An empty paragraph at the caret, before the block that follows its text (the marker, the caret
 * on it) or after the one before it (the caret staying at the text's start). The line ending
 * already written between the text and the block, which sets the block apart, stays the
 * marker's on the block's side, so Backspace or Delete takes back exactly what Enter wrote. */
static litryn_result blank_beside_block(litryn_allocator allocator, const break_request *request,
                                        bool before, litryn_authored_edit_measurement measurement,
                                        litryn_authored_text_edit_plan **out_plan,
                                        litryn_authored_edit_disposition *out_disposition,
                                        litryn_authored_edit_capability *out_capability,
                                        litryn_authored_edit_measurement *out_measurement)
{
    static const unsigned char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const unsigned char *ending;
    size_t ending_length;
    litryn_edit_single_line_ending_bytes(request->line_ending, &ending, &ending_length);
    /* Whether a line ending stands between the caret and the block, spaces apart. */
    bool lined = false;
    litryn_result status = LITRYN_OK;
    for (size_t at = request->caret.start;
         status == LITRYN_OK && (before ? at < request->expected_length : at > 0);
         before ? ++at : --at)
    {
        unsigned char byte = 0;
        status = litryn_edit_source_byte(request->source, request->expected_revision,
                                         before ? at : at - 1, &byte, &measurement);
        lined = byte == '\n' || byte == '\r';
        if (lined || (byte != ' ' && byte != '\t'))
        {
            break;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    unsigned char bytes[sizeof(marker) + 12];
    size_t n = 0;
    for (size_t i = 0; i < (before ? 2u : lined ? 0u : 1u); ++i, n += ending_length)
    {
        memcpy(bytes + n, ending, ending_length);
    }
    const size_t caret = n;
    memcpy(bytes + n, marker, sizeof(marker) - 1);
    n += sizeof(marker) - 1;
    for (size_t i = 0; i < (before ? (lined ? 0u : 1u) : 2u); ++i, n += ending_length)
    {
        memcpy(bytes + n, ending, ending_length);
    }
    const size_t at = request->caret.start;
    status = litryn_edit_end_atoms_at(request->source, request->expected_revision,
                                      request->expected_length, at, bytes, &n, NULL, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){.source = request->source,
                                     .source_id = request->source_id,
                                     .expected_revision = request->expected_revision,
                                     .expected_length = request->expected_length},
        at, at, bytes, n, caret, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, measurement, out_plan,
        out_disposition, out_capability, out_measurement);
    if (status != LITRYN_OK || !*out_plan)
    {
        return status;
    }
    if (before)
    {
        litryn_authored_edit_post_selection *post =
            &litryn_authored_plan_draft_get(*out_plan)->post_selection;
        post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        return LITRYN_OK;
    }
    return caret_retained(*out_plan, at, LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
}

/* Enter at a caret inside a paragraph (not at its displayed edges, which the structure planner
 * places itself), in its direct Text or in a fixed scope's. */
static litryn_result paragraph_break_plan(litryn_allocator allocator, const break_request *request,
                                          const litryn_authored_content_scope *content_scope,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_edit_measurement component_measurement = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_capability component_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition component_disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *component_plan = NULL;
    litryn_edit_paragraph_context paragraph = {0};
    litryn_edit_text_context text = {0};
    litryn_authored_node_info owner_info;
    litryn_authored_handle first = {0};
    litryn_authored_handle last = {0};
    litryn_authored_kind first_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind last_kind = LITRYN_AUTHORED_DOCUMENT;
    size_t selected_index = 0;
    bool start = false, end = false;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL || request->source == NULL ||
        request->syntax == NULL || request->result == NULL ||
        !litryn_source_id_is_valid(request->source_id) ||
        !litryn_authored_handle_is_valid(request->paragraph) || request->caret.length != 0 ||
        request->caret.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->caret.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->caret.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->caret.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->caret.start_affinity != request->caret.end_affinity ||
        request->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        request->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_authored_edit_validate_state(request->source, request->syntax, request->result,
                                                 request->source_id, request->expected_revision,
                                                 request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_node(request->result, request->paragraph, &owner_info);
    ++measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (owner_info.kind != LITRYN_AUTHORED_PARAGRAPH)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    {
        status = litryn_edit_find_scoped_paragraph_context(request->syntax, request->result,
                                                           request->paragraph, content_scope,
                                                           &paragraph, &measurement, &capability);
        /* A windowed caller projected this paragraph first, its inline objects as atoms: they
         * stay where they are on either side of the break. */
        paragraph.atoms = content_scope && content_scope->windowed;
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            status = litryn_edit_paragraph_children(request->result, &paragraph, request->text,
                                                    true, &first, &first_kind, &last, &last_kind,
                                                    &selected_index, &measurement, &capability);
        }
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION)
        {
            /* Direct-child lookup missed: only the checked fixed-scope model
             * may establish a descendant Text. */
            status = plan_formatted_break(allocator, request, content_scope, &component_plan,
                                          &component_disposition, &component_capability,
                                          &component_measurement);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&measurement, component_measurement);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (component_plan != NULL)
            {
                litryn_authored_plan_draft_get(component_plan)->measurement = measurement;
            }
            *out_plan = component_plan;
            *out_disposition = component_disposition;
            *out_capability = component_capability;
            if (out_measurement != NULL)
            {
                *out_measurement = measurement;
            }
            return LITRYN_OK;
        }
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            const litryn_authored_text_edit_request text_request = {
                .source = request->source,
                .syntax = request->syntax,
                .result = request->result,
                .source_id = request->source_id,
                .expected_revision = request->expected_revision,
                .expected_length = request->expected_length,
                .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
                .target = request->text,
                .selection = request->caret,
                .replacement = NULL,
                .replacement_length = 0,
            };
            status = litryn_edit_find_scoped_text_context(&text_request, allocator, content_scope,
                                                          &text, &measurement, &capability);
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (text.paragraph_entry != paragraph.syntax_entry ||
            !litryn_edit_selection_valid(&text, request->caret))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        start = selected_index == 0 &&
                (request->caret.start == text.start ||
                 litryn_edit_selected_horizontal_source(&text, text.start, request->caret.start));
        end = selected_index + 1 == paragraph.info.child_count &&
              (request->caret.start == text.end ||
               litryn_edit_selected_horizontal_source(&text, request->caret.start, text.end));
    }
    if (start || end)
    {
        /* A paragraph's edge: its own Enter (litryn_authored_content_structure_plan_create). */
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    {
        /* Text a \\block, a \\quote or a heading follows (or precedes) in its source paragraph, no
         * blank line between, ends (or starts) a paragraph of its own: Enter at that end (or start)
         * writes an empty paragraph there, as at any paragraph's edge, since a blank line alone
         * would change nothing shown (EDITING "Enter"). */
        bool block_after = false, block_before = false;
        if (spaces_only(&text, request->caret.start, text.end) &&
            selected_index + 1 < paragraph.info.child_count)
        {
            status = block_child(request->result, &paragraph, selected_index + 1, &block_after,
                                 &measurement);
        }
        if (status == LITRYN_OK && !block_after &&
            spaces_only(&text, text.start, request->caret.start) && selected_index > 0)
        {
            status = block_child(request->result, &paragraph, selected_index - 1, &block_before,
                                 &measurement);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (block_after || block_before)
        {
            litryn_edit_destroy_text_context(allocator, &text);
            return blank_beside_block(allocator, request, block_after, measurement, out_plan,
                                      out_disposition, out_capability, out_measurement);
        }
    }
    const split_request split = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .paragraph = request->paragraph,
        .text = request->text,
        .selection = request->caret,
        .line_ending = request->line_ending,
    };
    status = plan_ordinary_split_from_context(
        allocator, &split, &paragraph, &text, selected_index, (litryn_authored_edit_measurement){0},
        &component_plan, &component_disposition, &component_capability, &component_measurement);
    litryn_edit_destroy_text_context(allocator, &text);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    status = litryn_edit_include_edit_measurement(&measurement, component_measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (component_capability != LITRYN_AUTHORED_EDIT_CAPABLE || component_plan == NULL)
    {
        capability = component_capability;
        goto done;
    }
    if (component_disposition != LITRYN_AUTHORED_EDIT_PREPARED &&
        component_disposition != LITRYN_AUTHORED_EDIT_NOOP)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    litryn_authored_plan_draft_get(component_plan)->measurement = measurement;
    *out_plan = component_plan;
    *out_disposition = component_disposition;
    *out_capability = component_capability;
    if (out_measurement != NULL)
    {
        *out_measurement = measurement;
    }
    return LITRYN_OK;
done:
    litryn_edit_destroy_text_context(allocator, &text);
    litryn_authored_text_edit_plan_destroy(component_plan);
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                   out_capability, out_measurement);
}

/* Whether only blank lines and comment lines (a trivia node holding a comment) stand between two
 * paragraphs of one body, and whether a comment is among them (`comments`). */
static bool syntax_paragraph_gap_supported(const litryn_syntax_tree *syntax, size_t owner,
                                           size_t left, size_t right, bool *comments,
                                           litryn_authored_edit_measurement *measurement)
{
    *comments = false;
    const litryn_syntax_record *left_record = litryn_syntax_record_at(syntax, left);
    if (left_record == NULL || left_record->type != LITRYN_SYNTAX_RECORD_NODE ||
        left_record->as.node.entries > SIZE_MAX - left)
    {
        return false;
    }
    size_t entry = left + left_record->as.node.entries;
    while (entry < right)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        ++measurement->syntax_records_inspected;
        if (record == NULL || record->type != LITRYN_SYNTAX_RECORD_NODE ||
            (record->as.node.kind != LITRYN_SYNTAX_BLANK_LINE &&
             record->as.node.kind != LITRYN_SYNTAX_TRIVIA) ||
            litryn_syntax_parent_entry(syntax, entry) != owner || record->as.node.entries == 0 ||
            record->as.node.entries > right - entry)
        {
            return false;
        }
        for (size_t i = entry + 1;
             record->as.node.kind == LITRYN_SYNTAX_TRIVIA && i < entry + record->as.node.entries;
             ++i)
        {
            const litryn_syntax_record *child = litryn_syntax_record_at(syntax, i);
            ++measurement->syntax_records_inspected;
            *comments = *comments || (child->type == LITRYN_SYNTAX_RECORD_NODE &&
                                      child->as.node.kind == LITRYN_SYNTAX_COMMENT);
        }
        entry += record->as.node.entries;
    }
    return entry == right;
}

/* One run of whitespace in a joined gap, [at, end) of `gap` (which starts at source `base`): its
 * line endings after the first go, so it ends one line, its indentation kept. False when it holds
 * anything else or no line ending. */
static bool comment_run(const unsigned char *gap, size_t base, size_t at, size_t end,
                        litryn_authored_plan_edit *edits, size_t *count)
{
    size_t first = SIZE_MAX, last = SIZE_MAX;
    for (size_t i = at; i < end; ++i)
    {
        const unsigned char b = gap[i];
        if (b != ' ' && b != '\t' && b != '\r' && b != '\n')
        {
            return false;
        }
        if (b == '\r' || b == '\n')
        {
            first =
                first == SIZE_MAX ? i + (b == '\r' && i + 1 < end && gap[i + 1] == '\n') : first;
            last = i;
        }
    }
    if (first == SIZE_MAX)
    {
        return false;
    }
    if (last > first)
    {
        edits[(*count)++] = (litryn_authored_plan_edit){base + first + 1, last - first, NULL, 0};
    }
    return true;
}

/* Two paragraphs with comment lines between them join as one paragraph keeping each comment on a
 * line of its own, where it was: a comment line in text is one inside a paragraph (LANGUAGE,
 * FRONTEND "Comments and Lua"), and the only spelling that keeps it. Only the blank lines go, each
 * run of line endings left one; the line endings around the comments read as one space between
 * the joined texts (EDITING "Comment lines in text"). The caret stands at the left paragraph's end.
 */
static litryn_result comment_join_plan(litryn_allocator allocator, const join_request *request,
                                       size_t first, size_t last, const unsigned char *gap,
                                       size_t left_end, size_t right_start,
                                       litryn_authored_edit_measurement measurement,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    size_t comments = 0;
    for (size_t i = first; i < last; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, i);
        comments += record->type == LITRYN_SYNTAX_RECORD_NODE &&
                    record->as.node.kind == LITRYN_SYNTAX_COMMENT;
    }
    litryn_authored_plan_edit local[8];
    litryn_authored_plan_edit *edits = local;
    const size_t capacity = comments + 1;
    size_t bytes = 0;
    if (capacity > sizeof(local) / sizeof(*local))
    {
        if (capacity > SIZE_MAX / sizeof(*edits))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = capacity * sizeof(*edits);
        const litryn_result status = litryn_edit_allocate_counted(
            allocator, bytes, _Alignof(litryn_authored_plan_edit), (void **)&edits, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    size_t count = 0;
    size_t run = left_end;
    bool whole = true;
    for (size_t i = first; whole && i <= last; ++i)
    {
        const litryn_syntax_record *record =
            i < last ? litryn_syntax_record_at(request->syntax, i) : NULL;
        if (record && (record->type != LITRYN_SYNTAX_RECORD_NODE ||
                       record->as.node.kind != LITRYN_SYNTAX_COMMENT))
        {
            continue;
        }
        const size_t start = record ? litryn_edit_record_start(request->syntax, i) : right_start;
        whole = start >= run && start <= right_start &&
                comment_run(gap, left_end, run - left_end, start - left_end, edits, &count);
        run = record ? start + record->as.node.length : right_start;
    }
    litryn_result status = LITRYN_OK;
    if (!whole)
    {
        status =
            litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA, measurement,
                                    out_plan, out_disposition, out_capability, out_measurement);
    }
    else
    {
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){request->source, request->source_id,
                                         request->expected_revision, request->expected_length},
            edits, count, left_end, right_start, left_end, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, measurement, out_plan, out_disposition, out_capability,
            out_measurement);
    }
    if (bytes != 0)
    {
        litryn_deallocate(allocator, edits, bytes, _Alignof(litryn_authored_plan_edit));
    }
    return status;
}

static bool whitespace_gap(const unsigned char *bytes, size_t length)
{
    bool newline = false;
    for (size_t i = 0; i < length; ++i)
    {
        if (bytes[i] != ' ' && bytes[i] != '\t' && bytes[i] != '\r' && bytes[i] != '\n')
        {
            return false;
        }
        newline = newline || bytes[i] == '\r' || bytes[i] == '\n';
    }
    return newline;
}

static litryn_authored_text_edit_request text_request_for_join(const join_request *request,
                                                               litryn_authored_handle text)
{
    const litryn_authored_text_edit_request result = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = text,
        .selection = {.start = 0,
                      .length = 0,
                      .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      .end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        .replacement = NULL,
        .replacement_length = 0,
    };
    return result;
}

static litryn_result join_remove(litryn_authored_plan_edit *edits, size_t *count, size_t start,
                                 size_t end)
{
    if (start == end)
    {
        return LITRYN_OK;
    }
    if (start > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (*count != 0)
    {
        litryn_authored_plan_edit *previous = &edits[*count - 1];
        const size_t previous_end = previous->start + previous->delete_length;
        if (previous_end > start)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (previous_end == start)
        {
            previous->delete_length = end - previous->start;
            return LITRYN_OK;
        }
    }
    edits[(*count)++] = (litryn_authored_plan_edit){start, end - start, NULL, 0};
    return LITRYN_OK;
}

/* The run of spaces and tabs from `at` towards `limit` (forward, or backward from `at` down to
 * `limit`): its far end in *out. */
static litryn_result join_run(const join_request *r, size_t at, size_t limit, bool forward,
                              size_t *out, litryn_authored_edit_measurement *work)
{
    *out = at;
    while (forward ? *out < limit : *out > limit)
    {
        unsigned char byte;
        const litryn_result status = litryn_source_copy(r->source, r->expected_revision,
                                                        forward ? *out : *out - 1, 1, &byte);
        ++work->source_bytes_copied;
        ++work->context_bytes_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        *out += forward ? 1 : (size_t)-1;
    }
    return LITRYN_OK;
}

/* Takes [start, end) out of the removals (each one's bytes outside it stay removed). */
static litryn_result join_keep(litryn_authored_plan_edit *edits, size_t *count, size_t capacity,
                               size_t start, size_t end)
{
    for (size_t i = 0; start < end && i < *count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        const size_t edit_end = edit.start + edit.delete_length;
        if (edit_end <= start || edit.start >= end)
        {
            continue;
        }
        const bool before = edit.start<start, after = edit_end> end;
        if (before && after)
        {
            if (*count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memmove(edits + i + 1, edits + i, (*count - i) * sizeof(*edits));
            ++*count;
            edits[i].delete_length = start - edit.start;
            edits[i + 1] = (litryn_authored_plan_edit){end, edit_end - end, NULL, 0};
            return LITRYN_OK;
        }
        if (before)
        {
            edits[i].delete_length = start - edit.start;
        }
        else if (after)
        {
            edits[i] = (litryn_authored_plan_edit){end, edit_end - end, NULL, 0};
        }
        else
        {
            memmove(edits + i, edits + i + 1, (*count - i - 1) * sizeof(*edits));
            --*count;
            --i;
        }
    }
    return LITRYN_OK;
}

/* The fixed scope of a paragraph's projection whose whole source ends (`end`) or starts at `at`,
 * directly inside context `parent`, or SIZE_MAX. */
static litryn_result join_scope_at(const litryn_authored_profile_projection *projection,
                                   size_t parent, size_t at, bool end, size_t *out,
                                   litryn_authored_profile_context *out_scope,
                                   litryn_authored_edit_measurement *work)
{
    *out = SIZE_MAX;
    const size_t count = litryn_authored_profile_projection_context_count(projection);
    for (size_t i = 1; i < count; ++i)
    {
        litryn_authored_profile_context scope;
        const litryn_result status =
            litryn_authored_profile_projection_context(projection, i, &scope);
        ++work->profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (scope.parent != parent || !scope.has_whole_origin || !scope.has_open_origin ||
            !scope.has_close_origin || scope.whole_origin.source_entry)
        {
            continue;
        }
        const size_t edge =
            end ? scope.whole_origin.start + scope.whole_origin.length : scope.whole_origin.start;
        if (edge == at)
        {
            *out = i;
            *out_scope = scope;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether spans `a` and `b` (LANGUAGE §12: Enter splits one into two, its header copied) have
 * the same header bytes, each one the span planners admit (litryn_edit_span_scope_header). */
static litryn_result join_same_span(const join_request *r, litryn_authored_profile_context a,
                                    litryn_authored_profile_context b, bool *out,
                                    litryn_authored_edit_measurement *work)
{
    *out = false;
    const litryn_authored_paragraph_text_request request = {.source = r->source,
                                                            .syntax = r->syntax,
                                                            .result = r->result,
                                                            .source_id = r->source_id,
                                                            .expected_revision =
                                                                r->expected_revision,
                                                            .expected_length = r->expected_length};
    bool spans[2] = {false, false};
    size_t ends[2] = {0, 0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status =
        litryn_edit_span_scope_header(&request, a, &spans[0], &ends[0], NULL, work, &capability);
    if (status == LITRYN_OK && spans[0] && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_span_scope_header(&request, b, &spans[1], &ends[1], NULL, work,
                                               &capability);
    }
    if (status != LITRYN_OK || !spans[0] || !spans[1] ||
        capability != LITRYN_AUTHORED_EDIT_CAPABLE ||
        ends[0] - a.whole_origin.start != ends[1] - b.whole_origin.start)
    {
        return status;
    }
    for (size_t k = 0; k < ends[0] - a.whole_origin.start; ++k)
    {
        unsigned char left, right;
        status = litryn_edit_source_byte(r->source, r->expected_revision, a.whole_origin.start + k,
                                         &left, work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_source_byte(r->source, r->expected_revision,
                                             b.whole_origin.start + k, &right, work);
        }
        if (status != LITRYN_OK || left != right)
        {
            return status;
        }
    }
    *out = true;
    return LITRYN_OK;
}

/* Widens a join's removal [*start, *end) over the closing braces of the wrappers ending the left
 * paragraph and the headers of the wrappers of the same kinds starting the right one, outermost
 * first, while they pair: fixed scopes of one kind, or spans of the same header bytes. Every
 * context here is a fixed scope (its header canonical, its brace one byte) or a span, proved by
 * the caller. */
static litryn_result join_wrappers(const join_request *r,
                                   const litryn_authored_formatted_text sides[2], size_t *start,
                                   size_t *end, litryn_authored_edit_measurement *work)
{
    size_t left = sides[0].block.root_context, right = sides[1].block.root_context;
    for (;;)
    {
        litryn_authored_profile_context a, b;
        size_t i, j;
        litryn_result status = join_scope_at(sides[0].projection, left, *start, true, &i, &a, work);
        if (status == LITRYN_OK && i != SIZE_MAX)
        {
            status = join_scope_at(sides[1].projection, right, *end, false, &j, &b, work);
        }
        bool same = false;
        if (status == LITRYN_OK && i != SIZE_MAX && j != SIZE_MAX &&
            a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE &&
            b.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
        {
            status = join_same_span(r, a, b, &same, work);
        }
        if (status != LITRYN_OK || i == SIZE_MAX || j == SIZE_MAX || a.kind != b.kind ||
            (a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE && !same) ||
            a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH)
        {
            return status;
        }
        *start = a.close_origin.start;
        *end = b.open_origin.start + b.open_origin.length;
        left = i;
        right = j;
    }
}

/* Suppressed exterior formatting is not a surviving logical separator. Remove
 * only its proved whitespace fragments, retaining every scope delimiter and atom.
 * Immediate source joins with ambiguous literal syntax conservatively refuse. */
static litryn_result visible_join_plan(litryn_allocator allocator, const join_request *r,
                                       const litryn_authored_formatted_text sides[2],
                                       size_t left_end, size_t right_start,
                                       litryn_authored_edit_measurement work,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t capacity = 5; /* The separator's removal, and the kept runs' splits. */
    size_t count = 0;
    size_t bytes = 0;
    litryn_authored_plan_edit local[8];
    litryn_authored_plan_edit *edits = local;
    litryn_result status = LITRYN_OK;
    for (size_t side = 0; side < 2; ++side)
    {
        if (!litryn_edit_add_size(
                capacity, litryn_authored_profile_projection_event_count(sides[side].projection),
                &capacity))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    if (capacity > sizeof(local) / sizeof(*local))
    {
        if (capacity > SIZE_MAX / sizeof(*edits))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = capacity * sizeof(*edits);
        status = litryn_edit_allocate_counted(allocator, bytes, _Alignof(litryn_authored_plan_edit),
                                              (void **)&edits, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    /* Wrappers of one kind closing the left paragraph and opening the right one join into one, as
     * Enter split them (LANGUAGE §12: neither holds a blank line): `\\strong{a}⏎⏎\\strong{b}`
     * joins as `\\strong{ab}`, outermost first, while the kinds pair; spans while their headers
     * are the same bytes. */
    size_t join_start = left_end, join_end = right_start;
    status = join_wrappers(r, sides, &join_start, &join_end, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        if (side == 1)
        {
            status = join_remove(edits, &count, join_start, join_end);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        const litryn_authored_formatted_text *current = &sides[side];
        const litryn_authored_profile_projection *projection = current->projection;
        const litryn_authored_paragraph_text_request request = {
            .source = r->source,
            .syntax = r->syntax,
            .result = r->result,
            .source_id = r->source_id,
            .expected_revision = r->expected_revision,
            .expected_length = r->expected_length,
            .paragraph = side ? r->right : r->left};
        const size_t nc = litryn_authored_profile_projection_context_count(projection);
        for (size_t i = 1; i < nc; ++i)
        {
            litryn_authored_profile_context scope;
            const unsigned char *opening;
            size_t length;
            bool span = false, link = false;
            size_t header_end = 0;
            status = litryn_authored_profile_projection_context(projection, i, &scope);
            /* A scope closing before the left paragraph's end or opening after the right one's
             * start is not at the seam, as a \\quote written in the same source paragraph as the
             * text it follows or precedes (no blank line between): the join leaves its bytes as
             * they are. */
            if (status == LITRYN_OK && scope.has_whole_origin &&
                (side ? scope.whole_origin.start > right_start
                      : scope.whole_origin.start + scope.whole_origin.length < left_end))
            {
                continue;
            }
            /* A \\link is admitted as a span is; it pairs with none (join_same_span), so links
             * at the seam stay apart. */
            if (status == LITRYN_OK)
            {
                status = litryn_edit_span_scope_header(&request, scope, &span, &header_end, &link,
                                                       &work, &capability);
            }
            if (status == LITRYN_OK && !span)
            {
                status = litryn_edit_fixed_scope_header(&request, scope, &opening, &length, &work,
                                                        &capability);
            }
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        const size_t ne = litryn_authored_profile_projection_event_count(projection);
        for (size_t i = 0; i < ne; ++i)
        {
            litryn_authored_profile_event event;
            litryn_authored_text_fragment fragment;
            status = litryn_authored_profile_projection_event(projection, i, &event);
            ++work.profile_events_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
            {
                continue;
            }
            status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
            ++work.text_fragments_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            size_t a = fragment.origin.start;
            size_t b = a + fragment.origin.length;
            if (side == 0)
            {
                if (b <= current->visible_end)
                {
                    continue;
                }
                if (a < current->visible_end)
                {
                    a = current->visible_end;
                }
            }
            else
            {
                if (a >= current->visible_start)
                {
                    continue;
                }
                if (b > current->visible_start)
                {
                    b = current->visible_start;
                }
            }
            bool white, newline;
            status = litryn_edit_whitespace_source_range(r->source, r->expected_revision, a, b,
                                                         false, &white, &newline, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (!white || fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                goto done;
            }
            /* A scope holding nothing but spaces (`\nobreak{ }`) is written content: it stays. */
            if (event.context != 0)
            {
                litryn_authored_profile_context scope;
                bool only = false;
                status =
                    litryn_authored_profile_projection_context(projection, event.context, &scope);
                if (status == LITRYN_OK && scope.has_open_origin && scope.has_close_origin &&
                    !scope.open_origin.source_entry && !scope.close_origin.source_entry)
                {
                    status = litryn_edit_whitespace_source_range(
                        r->source, r->expected_revision,
                        scope.open_origin.start + scope.open_origin.length,
                        scope.close_origin.start, false, &only, &newline, &work);
                }
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                if (only)
                {
                    continue;
                }
            }
            status = join_remove(edits, &count, a, b);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
    }
    /* The spaces and tabs written at the seam's edge stay as they are: Enter left them there, at
     * the end of the paragraph before or the start of the one after (`corner. ⏎⏎Yet` →
     * `corner. Yet`), beside the text or beside the line endings between, a wrapper's delimiters
     * apart (`here. ⏎⏎\\strong{B}`). With spaces on both sides the left ones stay
     * (`a ⏎⏎ b` → `a b`); nothing is added where there were none. */
    size_t runs[4][2] = {{sides[0].visible_end, 0}, {0, 0}, {0, 0}, {0, sides[1].visible_start}};
    size_t lines[2] = {sides[0].visible_end, sides[1].visible_start};
    for (size_t side = 0; status == LITRYN_OK && side < 2; ++side)
    {
        /* The first line ending after the left text, the last before the right one. */
        while (side ? lines[1] > lines[0] : lines[0] < lines[1])
        {
            unsigned char byte;
            status = litryn_source_copy(r->source, r->expected_revision,
                                        side ? lines[1] - 1 : lines[0], 1, &byte);
            ++work.source_bytes_copied;
            if (status != LITRYN_OK || byte == '\n' || byte == '\r')
            {
                break;
            }
            lines[side] += side ? (size_t)-1 : 1;
        }
    }
    runs[1][1] = lines[0];
    runs[2][0] = lines[1];
    if (status == LITRYN_OK)
    {
        status = join_run(r, runs[0][0], lines[0], true, &runs[0][1], &work);
    }
    if (status == LITRYN_OK)
    {
        status = join_run(r, runs[1][1], runs[0][1], false, &runs[1][0], &work);
    }
    if (status == LITRYN_OK)
    {
        status = join_run(r, runs[2][0], runs[3][1], true, &runs[2][1], &work);
    }
    if (status == LITRYN_OK)
    {
        status = join_run(r, runs[3][1], runs[2][1], false, &runs[3][0], &work);
    }
    const bool left_spaced = runs[0][0] < runs[0][1] || runs[1][0] < runs[1][1];
    /* A line ending past the blank line, between them and nothing else, is a space written as a
     * line ending, as Enter beside one leaves it (`for⏎each` → `for⏎⏎⏎each`): the last stays
     * with the right paragraph's run (`for⏎⏎⏎each` → `for⏎each`). */
    size_t endings = 0, last = lines[1];
    for (size_t at = lines[0]; status == LITRYN_OK && !left_spaced && at < lines[1]; ++at)
    {
        unsigned char byte;
        status = litryn_source_copy(r->source, r->expected_revision, at, 1, &byte);
        ++work.source_bytes_copied;
        ++work.context_bytes_inspected;
        if (status != LITRYN_OK || (byte != '\n' && byte != '\r' && byte != ' ' && byte != '\t'))
        {
            endings = 0;
            break;
        }
        if (byte == '\n' || byte == '\r')
        {
            /* CRLF is one line ending. */
            unsigned char next = 0;
            if (byte == '\r' && at + 1 < lines[1])
            {
                status = litryn_source_copy(r->source, r->expected_revision, at + 1, 1, &next);
                ++work.source_bytes_copied;
            }
            last = at;
            at += next == '\n';
            ++endings;
        }
    }
    if (status == LITRYN_OK && endings > 2)
    {
        runs[2][0] = last;
    }
    for (size_t i = left_spaced ? 0 : 2; status == LITRYN_OK && i < (left_spaced ? 2u : 4u); ++i)
    {
        status = join_keep(edits, &count, capacity, runs[i][0], runs[i][1]);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    /* The end of the spaces kept: Backspace's caret stays before the text it stood before. */
    const size_t kept_end = left_spaced ? (runs[1][0] < runs[1][1] ? runs[1][1] : runs[0][1])
                            : runs[3][0] < runs[3][1] ? runs[3][1]
                                                      : runs[2][1];
    const bool kept = left_spaced || runs[2][0] < runs[2][1] || runs[3][0] < runs[3][1];
    /* A bare name the joined text would continue (`\\page-number` then `Next`) is ended by
     * empty options, `()`, at its end (LANGUAGE §12 "Tokens"); the batch's command seams are then
     * proved here, its comment and delimiter seams as for any join. */
    bool terminated = false;
    for (size_t i = 0; i < count; ++i)
    {
        bool terminate = false;
        bool dot = false;
        status = litryn_edit_command_join(r->source, r->syntax, edits, count, i, &terminate, &dot,
                                          &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (terminate)
        {
            if (edits[i].insert_length)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            /* The name end, and the dot it goes before, which the edit then takes in. */
            static const unsigned char body[] = LITRYN_EDIT_NAME_END ".";
            edits[i].insert = body;
            edits[i].insert_length = sizeof(body) - 2 + dot;
            edits[i].start -= dot;
            edits[i].delete_length += dot;
            terminated = true;
        }
    }
    for (size_t i = 0; terminated && i < count; ++i)
    {
        bool shield = false;
        status = litryn_edit_comment_join(r->source, r->syntax, edits, count, i, &shield, &work,
                                          &capability);
        if (status == LITRYN_OK && shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    status =
        terminated
            ? litryn_edit_join_delimiter_check(r->source, edits, count, &work, &capability)
            : litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    /* Map the content-side boundary through the actual staged transaction.
     * A shield at/after it is not a character inserted before the caret. The left paragraph's
     * displayed end includes an object (an atom of its windowed projection) ending it, and the
     * empty body a bare name's end gained here. */
    size_t old_post = sides[0].visible_end;
    for (size_t i = 0; i < sides[0].block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        status = litryn_authored_profile_projection_event(sides[0].projection,
                                                          sides[0].block.first_event + i, &event);
        ++work.profile_events_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_origin whole;
        if (event.kind != LITRYN_AUTHORED_PROFILE_ATOM)
        {
            continue;
        }
        status = litryn_edit_node_whole(r->result, event.owner, &whole);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!whole.source_entry && whole.start + whole.length > old_post &&
            whole.start + whole.length <= left_end)
        {
            old_post = whole.start + whole.length;
        }
    }
    size_t post = old_post;
    for (size_t i = 0; i < count && edits[i].start < old_post; ++i)
    {
        if (edits[i].delete_length > old_post - edits[i].start || edits[i].delete_length > post)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        post -= edits[i].delete_length;
        if (!litryn_edit_add_size(post, edits[i].insert_length, &post))
        {
            status = LITRYN_ERROR_OVERFLOW;
            goto done;
        }
    }
    for (size_t i = 0; terminated && i < count; ++i)
    {
        post += edits[i].start == old_post ? edits[i].insert_length : 0;
    }
    /* Backspace leaves the kept spaces before the caret, Delete after it: the caret stays at the
     * text it stood beside. */
    if (kept && !r->forward)
    {
        post = kept_end;
        for (size_t i = 0; i < count && edits[i].start + edits[i].delete_length <= kept_end; ++i)
        {
            post = post - edits[i].delete_length + edits[i].insert_length;
        }
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length, post,
        0, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
done:
    if (edits != local)
    {
        litryn_deallocate(allocator, edits, bytes, _Alignof(litryn_authored_plan_edit));
    }
    if (status == LITRYN_OK && capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    return status;
}

static litryn_result paragraph_join_plan(litryn_allocator allocator, const join_request *request,
                                         const litryn_authored_content_scope *content_scope,
                                         const litryn_authored_formatted_text *sides,
                                         litryn_authored_edit_measurement measurement,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement)
{
    litryn_edit_paragraph_context left_paragraph = {0};
    litryn_edit_paragraph_context right_paragraph = {0};
    litryn_authored_handle left_first = {0};
    litryn_authored_handle left_last = {0};
    litryn_authored_handle right_first = {0};
    litryn_authored_handle right_last = {0};
    litryn_authored_kind left_first_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind left_last_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind right_first_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind right_last_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_origin left_item_origin;
    litryn_authored_origin right_item_origin;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    unsigned char *gap = NULL;
    bool commented = false;
    size_t selected = 0;
    size_t left_end;
    size_t right_start;
    size_t gap_length = 0;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || content_scope == NULL ||
        sides == NULL || out_plan == NULL || out_disposition == NULL || out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_authored_edit_validate_state(request->source, request->syntax, request->result,
                                                 request->source_id, request->expected_revision,
                                                 request->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (litryn_authored_handle_equal(request->left, request->right))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    status = litryn_edit_find_scoped_paragraph_context(request->syntax, request->result,
                                                       request->left, content_scope,
                                                       &left_paragraph, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_find_scoped_paragraph_context(request->syntax, request->result,
                                                       request->right, content_scope,
                                                       &right_paragraph, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* A windowed projection (Backspace and Delete window at the caret) admits each paragraph's
     * inline objects as atoms, kept whole beside the joined seam. */
    left_paragraph.atoms = right_paragraph.atoms = content_scope->windowed;
    left_paragraph.realized = right_paragraph.realized = content_scope->realized;
    if (left_paragraph.owner_entry != right_paragraph.owner_entry ||
        left_paragraph.syntax_entry >= right_paragraph.syntax_entry ||
        !syntax_paragraph_gap_supported(request->syntax, left_paragraph.owner_entry,
                                        left_paragraph.syntax_entry, right_paragraph.syntax_entry,
                                        &commented, &measurement))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    status = litryn_edit_paragraph_children(
        request->result, &left_paragraph, (litryn_authored_handle){0}, false, &left_first,
        &left_first_kind, &left_last, &left_last_kind, &selected, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_paragraph_children(
        request->result, &right_paragraph, (litryn_authored_handle){0}, false, &right_first,
        &right_first_kind, &right_last, &right_last_kind, &selected, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_node_whole(request->result, left_last, &left_item_origin);
    ++measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    status = litryn_edit_node_whole(request->result, right_first, &right_item_origin);
    ++measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (left_item_origin.source_entry != 0 || right_item_origin.source_entry != 0 ||
        left_item_origin.length > SIZE_MAX - left_item_origin.start)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    left_end = left_item_origin.start + left_item_origin.length;
    right_start = right_item_origin.start;
    if (left_end >= right_start)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    gap_length = right_start - left_end;
    status = litryn_edit_allocate_counted(allocator, gap_length, 1, (void **)&gap, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    status =
        litryn_source_copy(request->source, request->expected_revision, left_end, gap_length, gap);
    measurement.source_bytes_copied += gap_length;
    measurement.context_bytes_inspected += gap_length;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!commented && !whitespace_gap(gap, gap_length))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    litryn_authored_handle body;
    litryn_authored_handle before;
    litryn_authored_handle after;
    litryn_authored_origin body_origin;
    litryn_authored_node_info info;
    status = litryn_edit_content_owner(request->result, content_scope, &body, &body_origin);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(request->result, body, &info);
    }
    ++measurement.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (info.child_count == SIZE_MAX)
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    litryn_authored_paragraph_gap placement = {.body = body, .slot_count = info.child_count + 1};
    const litryn_authored_text_edit_request located =
        text_request_for_join(request, request->right);
    status =
        litryn_edit_position_slot(&located, &placement, right_paragraph.origin.start, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (placement.slot == 0 || placement.slot >= info.child_count)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    status = litryn_authored_result_child(request->result, body, placement.slot - 1, &before);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_child(request->result, body, placement.slot, &after);
    }
    measurement.authored_records_inspected += 2;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!litryn_authored_handle_equal(before, request->left) ||
        !litryn_authored_handle_equal(after, request->right))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    if (commented)
    {
        status = comment_join_plan(
            allocator, request,
            left_paragraph.syntax_entry +
                litryn_syntax_record_at(request->syntax, left_paragraph.syntax_entry)
                    ->as.node.entries,
            right_paragraph.syntax_entry, gap, left_end, right_start, measurement, out_plan,
            out_disposition, out_capability, out_measurement);
        goto done;
    }
    status = visible_join_plan(allocator, request, sides, left_end, right_start, measurement,
                               out_plan, out_disposition, out_capability, out_measurement);
done:
    if (gap != NULL)
    {
        litryn_deallocate(allocator, gap, gap_length, 1);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    }
    return LITRYN_OK;
}

static litryn_result scoped_paragraph_join_stage(litryn_allocator allocator,
                                                 const join_request *request,
                                                 const litryn_authored_content_scope *content_scope,
                                                 litryn_authored_formatted_text out_sides[2],
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_sides == NULL ||
        out_plan == NULL || out_disposition == NULL || out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_formatted_text sides[2] = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_authored_paragraph_text_request r = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .paragraph = i ? request->right : request->left,
            .text = litryn_authored_handle_null()};
        litryn_authored_edit_measurement acquired = {0};
        status = litryn_edit_scoped_formatted_text_query(allocator, &r, content_scope, &sides[i],
                                                         &capability, &acquired);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, acquired);
        }
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE &&
            litryn_authored_handle_is_valid(request->seam[i]))
        {
            /* Several paragraphs in the source paragraph (a block's body beside its text): the
             * one at the seam. */
            litryn_authored_paragraph_text_request seam = r;
            seam.text = request->seam[i];
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_authored_profile_projection_destroy(sides[i].projection);
            sides[i] = (litryn_authored_formatted_text){0};
            status = litryn_edit_scoped_formatted_text_query(allocator, &seam, content_scope,
                                                             &sides[i], &capability, &acquired);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, acquired);
            }
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    status = paragraph_join_plan(allocator, request, content_scope, sides, work, &plan,
                                 &disposition, &capability, &work);
done:
    if (status != LITRYN_OK)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_authored_profile_projection_destroy(sides[i].projection);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    memcpy(out_sides, sides, sizeof(sides));
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* A persistent populated operand needs visible text on the retained side.
 * HardBreak and explicit/ordinary whitespace alone do not provide native caret
 * geometry for the structural profile. */
static litryn_result populated_interval(const litryn_authored_text_edit_request *r,
                                        const litryn_authored_formatted_text *context,
                                        litryn_authored_content_scope scope, size_t start,
                                        size_t end, litryn_authored_edit_measurement *work,
                                        bool *out)
{
    *out = false;
    for (size_t i = 0; i < context->block.event_count; ++i)
    {
        if (work->profile_events_inspected >= scope.records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        ++work->profile_events_inspected;
        litryn_authored_profile_event event;
        litryn_result status = litryn_authored_profile_projection_event(
            context->projection, context->block.first_event + i, &event);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_ATOM)
        {
            /* An inline object or a field's label (a window's atom) stands on its side with its
             * own two stops. */
            litryn_authored_origin whole;
            status = litryn_edit_node_whole(r->result, event.owner, &whole);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (whole.length && whole.start >= start && whole.start + whole.length <= end)
            {
                *out = true;
                return LITRYN_OK;
            }
            continue;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        litryn_authored_text_fragment fragment;
        status = litryn_authored_profile_projection_fragment(
            context->projection, context->block.first_event + i, &fragment);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++work->text_fragments_inspected;
        if (fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
            fragment.kind != LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION)
        {
            continue;
        }
        size_t a = fragment.origin.start + event.suppressed_prefix;
        size_t b = fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
        if (a < start)
        {
            a = start;
        }
        if (b > end)
        {
            b = end;
        }
        while (a < b)
        {
            unsigned char bytes[128];
            const size_t count = b - a < sizeof(bytes) ? b - a : sizeof(bytes);
            if (work->context_bytes_inspected > scope.bytes ||
                count > scope.bytes - work->context_bytes_inspected)
            {
                return LITRYN_ERROR_LIMIT;
            }
            status = litryn_source_copy(r->source, r->expected_revision, a, count, bytes);
            if (status != LITRYN_OK)
            {
                return status;
            }
            work->source_bytes_copied += count;
            work->context_bytes_inspected += count;
            for (size_t j = 0; j < count; ++j)
            {
                if (bytes[j] != ' ' && bytes[j] != '\t' && bytes[j] != '\r' && bytes[j] != '\n')
                {
                    *out = true;
                    return LITRYN_OK;
                }
            }
            a += count;
        }
    }
    return LITRYN_OK;
}

/* Enter at a paragraph's start writes the new empty paragraph before it, and the caret stays
 * where it was, at the start of the paragraph's text (EDITING "Enter"): `caret`, the
 * position before the plan, mapped past the marker. */
/* Backspace at the start of `paragraph`, child `selected` of the scope's Content of `count`, or
 * Delete at its end: an empty paragraph beside goes (its marker's correction, checked against
 * `retained` when given), or the paragraph beside joins it (*out_joined, `sides` the two
 * paragraphs' windowed projections, the caller's to destroy); with none beside, a no-op. */

static litryn_result
edge_join(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
          litryn_authored_content_scope scope, litryn_authored_handle paragraph, size_t selected,
          size_t count, bool backward, const litryn_authored_correction_text *retained,
          litryn_authored_formatted_text sides[2], litryn_authored_correction_side correction[2],
          litryn_authored_text_edit_plan **plan, litryn_authored_edit_disposition *disposition,
          litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *planned,
          bool *out_joined)
{
    *out_joined = false;
    *planned = (litryn_authored_edit_measurement){0};
    if (backward ? selected == 0 : selected + 1 >= count)
    {
        /* Nothing before the Content's first paragraph or after its last: the key changes
         * nothing, as in Word. */
        *disposition = LITRYN_AUTHORED_EDIT_NOOP;
        return LITRYN_OK;
    }
    litryn_authored_handle neighbor;
    litryn_result status = litryn_authored_result_child(
        r->result, scope.content, backward ? selected - 1 : selected + 1, &neighbor);
    ++planned->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_node_info neighbor_info;
    status = litryn_authored_result_node(r->result, neighbor, &neighbor_info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (neighbor_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_text_edit_request deletion = *r;
        deletion.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
        deletion.target = neighbor;
        deletion.replacement = NULL;
        litryn_authored_origin marker;
        litryn_authored_edit_measurement queried = {0};
        status = litryn_authored_content_blankline_query(allocator, &deletion, scope, &marker,
                                                         capability, &queried);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(planned, queried);
        }
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        deletion.selection = (litryn_authored_edit_selection){
            marker.start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        litryn_authored_edit_measurement corrected = {0};
        status = litryn_authored_paragraph_correction_stage(
            allocator, &deletion,
            backward ? LITRYN_AUTHORED_CORRECTION_BACKWARD : LITRYN_AUTHORED_CORRECTION_FORWARD,
            retained, correction, plan, disposition, capability, &corrected);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(planned, corrected);
        }
        return status;
    }
    litryn_authored_handle far = litryn_authored_handle_null();
    status = litryn_edit_seam_text(r->result, neighbor, backward, &far, planned);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const join_request join = {.source = r->source,
                               .syntax = r->syntax,
                               .result = r->result,
                               .source_id = r->source_id,
                               .expected_revision = r->expected_revision,
                               .expected_length = r->expected_length,
                               .left = backward ? neighbor : paragraph,
                               .right = backward ? paragraph : neighbor,
                               .seam = {backward ? far : r->target, backward ? r->target : far},
                               .forward = !backward};
    litryn_authored_edit_measurement joined = {0};
    status = scoped_paragraph_join_stage(allocator, &join, &scope, sides, plan, disposition,
                                         capability, &joined);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(planned, joined);
    }
    *out_joined = true;
    return status;
}

/* Every finalized edit, and the planner's complete shielding footprint, lies within the Content's
 * interior; else the plan is refused as BODY. */
static litryn_result plan_within(const litryn_authored_text_edit_plan *plan, size_t interior_start,
                                 size_t interior_end, litryn_authored_edit_capability *capability)
{
    size_t start;
    size_t length;
    litryn_result status = litryn_authored_text_edit_plan_footprint(plan, &start, &length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (start < interior_start || start > interior_end || length > interior_end - start)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    }
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (edit.start < interior_start || edit.start > interior_end ||
            edit.delete_length > interior_end - edit.start)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        }
    }
    return LITRYN_OK;
}

static bool work_within(const litryn_authored_edit_measurement *work,
                        litryn_authored_content_scope scope)
{
    return work->authored_records_inspected <= scope.records &&
           work->syntax_records_inspected <= scope.records &&
           work->profile_contexts_inspected <= scope.records &&
           work->profile_events_inspected <= scope.records &&
           work->text_fragments_inspected <= scope.records &&
           work->context_bytes_inspected <= scope.bytes;
}

/* The plan's caret: `caret` mapped past the plan's edits (after an insertion there), in text. */
static litryn_result caret_retained(litryn_authored_text_edit_plan *plan, size_t caret,
                                    litryn_authored_edit_affinity affinity)
{
    size_t mapped;
    const litryn_result status = litryn_authored_plan_map_retained(plan, caret, &mapped);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_edit_post_selection *post =
        &litryn_authored_plan_draft_get(plan)->post_selection;
    post->kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    post->start = mapped;
    post->length = 0;
    post->start_affinity = post->end_affinity = affinity;
    post->roles[0] = post->roles[1] = LITRYN_AUTHORED_SELECTION_TEXT;
    return LITRYN_OK;
}

/* `atom`: Enter at a caret whose whole projection refused, planned again windowed: committed only
 * where its paragraph holds an inline object, one atom of its flow. */
static litryn_result structure_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *input,
    litryn_authored_content_scope scope, litryn_authored_content_action action, bool atom,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work);

litryn_result litryn_authored_anchored_enter_plan(litryn_allocator allocator,
                                                  const litryn_authored_text_edit_request *r,
                                                  litryn_authored_content_scope scope,
                                                  bool *out_applies,
                                                  litryn_authored_text_edit_plan **out_plan,
                                                  litryn_authored_edit_disposition *out_disposition,
                                                  litryn_authored_edit_capability *out_capability,
                                                  litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    size_t position = 0;
    const litryn_result status =
        litryn_authored_anchored_edge(r, scope, out_applies, &position, &work);
    if (status != LITRYN_OK || !*out_applies)
    {
        return status;
    }
    litryn_authored_text_edit_request scoped = *r;
    scoped.content_scope = &scope;
    litryn_authored_origin object;
    litryn_result planned = litryn_edit_node_whole(r->result, r->target, &object);
    if (planned != LITRYN_OK)
    {
        return planned;
    }
    planned = litryn_edit_position_marker(allocator, &scoped, position, work, out_plan,
                                          out_disposition, out_capability, out_measurement);
    if (planned == LITRYN_OK && *out_plan && object.start == r->selection.start)
    {
        /* Before the object starting its paragraph: the caret stays before it. */
        planned = caret_retained(*out_plan, r->selection.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
        if (planned != LITRYN_OK)
        {
            litryn_authored_text_edit_plan_destroy(*out_plan);
            *out_plan = NULL;
        }
    }
    return planned;
}

litryn_result litryn_authored_anchored_join_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *input,
                                                 litryn_authored_content_scope scope,
                                                 bool *out_applies,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !input || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !scope.records || !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement planned = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_formatted_text sides[2] = {0};
    litryn_authored_correction_side correction[2] = {0};
    size_t position = 0;
    litryn_authored_text_edit_request scoped = *input;
    scoped.content_scope = &scope;
    const litryn_authored_text_edit_request *r = &scoped;
    litryn_result status = litryn_authored_anchored_edge(r, scope, out_applies, &position, &work);
    if (status != LITRYN_OK || !*out_applies)
    {
        return status;
    }
    litryn_authored_origin object;
    status = litryn_edit_node_whole(r->result, r->target, &object);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool backward = r->selection.start == object.start;
    /* As Backspace and Delete at a Text's edge: structure a separator parts from the caret is an
     * opaque neighbour, and the object one atom of its paragraph's flow. */
    scope.windowed = true;
    scope.window_start = scope.window_end = r->selection.start;
    size_t interior_start = 0;
    size_t interior_end = 0;
    status =
        litryn_edit_content_interior(r, scope, &interior_start, &interior_end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* The paragraph the object starts or ends: the scope's child ending or starting there. */
    litryn_authored_node_info content;
    status = litryn_authored_result_node(r->result, scope.content, &content);
    ++work.authored_records_inspected;
    litryn_authored_handle paragraph = litryn_authored_handle_null();
    size_t selected = SIZE_MAX;
    for (size_t i = 0; status == LITRYN_OK && selected == SIZE_MAX && i < content.child_count; ++i)
    {
        if (work.authored_records_inspected >= scope.records)
        {
            status = LITRYN_ERROR_LIMIT;
            break;
        }
        litryn_authored_handle child;
        litryn_authored_origin origin;
        status = litryn_authored_result_child(r->result, scope.content, i, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &origin);
        }
        work.authored_records_inspected += 2;
        if (status == LITRYN_OK && !origin.source_entry &&
            (backward ? origin.start : origin.start + origin.length) == position)
        {
            paragraph = child;
            selected = i;
        }
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (selected == SIZE_MAX)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    bool joined = false;
    status =
        edge_join(allocator, r, scope, paragraph, selected, content.child_count, backward, NULL,
                  sides, correction, &plan, &disposition, &capability, &planned, &joined);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    for (size_t i = 0; joined && i < 2; ++i)
    {
        bool populated = false;
        status = populated_interval(r, &sides[i], scope, interior_start, interior_end, &work,
                                    &populated);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!populated)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_SIDE;
            goto done;
        }
    }
    status = plan_within(plan, interior_start, interior_end, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* The caret stays at the object's edge: before it, or after it (and after the empty
         * options `()` a join inserted there to end its name). */
        status = caret_retained(plan, object.start,
                                backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
        for (size_t i = 0; status == LITRYN_OK && joined && !backward &&
                           i < litryn_authored_text_edit_plan_edit_count(plan);
             ++i)
        {
            litryn_source_edit edit;
            status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
            if (status == LITRYN_OK && edit.start == object.start + object.length)
            {
                litryn_authored_plan_draft_get(plan)->post_selection.start += edit.insert_length;
            }
        }
        if (status == LITRYN_OK && !backward)
        {
            litryn_authored_plan_draft_get(plan)->post_selection.start += object.length;
        }
    }
done:
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
        litryn_authored_profile_projection_destroy(correction[i].projection);
    }
    if (status == LITRYN_OK && !work_within(&work, scope))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        if (status != LITRYN_OK)
        {
            *out_plan = NULL;
            return status;
        }
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    litryn_authored_plan_draft_get(plan)->measurement = work;
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_content_structure_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *input,
    litryn_authored_content_scope scope, litryn_authored_content_action action,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!input || !out_capability)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (action != LITRYN_AUTHORED_CONTENT_BREAK || input->selection.length || scope.windowed)
    {
        return structure_plan(allocator, input, scope, action, false, out_plan, out_disposition,
                              out_capability, out_work);
    }
    /* A failed attempt leaves the caller's plan as it was (the whole attempt's refusal cleared
     * it). */
    litryn_authored_text_edit_plan *const kept = out_plan ? *out_plan : NULL;
    litryn_authored_edit_measurement whole = {0};
    litryn_result status = structure_plan(allocator, input, scope, action, false, out_plan,
                                          out_disposition, out_capability, &whole);
    if (status != LITRYN_OK || *out_capability != LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
    {
        if (status == LITRYN_OK && out_work)
        {
            *out_work = whole;
        }
        return status;
    }
    /* A paragraph holding an inline object (LANGUAGE §5): its whole projection refuses, a
     * window at the caret reads the object as one atom, kept whole on its side of the break. */
    scope.windowed = true;
    scope.window_start = scope.window_end = input->selection.start;
    litryn_authored_edit_measurement windowed = {0};
    status = structure_plan(allocator, input, scope, action, true, out_plan, out_disposition,
                            out_capability, &windowed);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&windowed, whole);
    }
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_plan_draft_get(*out_plan)->measurement = windowed;
    }
    if (status == LITRYN_OK && out_work)
    {
        *out_work = windowed;
    }
    if (status != LITRYN_OK)
    {
        if (*out_plan != kept)
        {
            litryn_authored_text_edit_plan_destroy(*out_plan);
        }
        *out_plan = kept;
    }
    return status;
}

static litryn_result structure_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *input,
    litryn_authored_content_scope scope, litryn_authored_content_action action, bool atom,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!input)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD ||
        action == LITRYN_AUTHORED_CONTENT_DELETE_FORWARD)
    {
        /* Structure a separator parts from the caret is an opaque neighbour (EDITING "Presentation
         * flow"). */
        scope.windowed = true;
        scope.window_start = scope.window_end = input->selection.start;
    }
    litryn_authored_text_edit_request scoped = *input;
    scoped.content_scope = &scope;
    const litryn_authored_text_edit_request *r = &scoped;
    if (!litryn_allocator_is_valid(allocator) || !r || !out_plan || !out_disposition ||
        !out_capability || !scope.records || !scope.bytes ||
        (r->target_kind != LITRYN_AUTHORED_EDIT_TEXT &&
         r->target_kind != LITRYN_AUTHORED_EDIT_BLANKLINE &&
         r->target_kind != LITRYN_AUTHORED_EDIT_PARAGRAPH_START) ||
        (r->selection.length && (action != LITRYN_AUTHORED_CONTENT_BREAK ||
                                 r->target_kind != LITRYN_AUTHORED_EDIT_TEXT)) ||
        (action != LITRYN_AUTHORED_CONTENT_REPLACE && r->replacement_length) ||
        action < LITRYN_AUTHORED_CONTENT_BREAK || action > LITRYN_AUTHORED_CONTENT_REPLACE ||
        r->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        r->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_edit_validate_text_request(r);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (r->expected_length > scope.bytes || r->syntax->records.count > scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement planned = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_edit_text_context text = {0};
    litryn_authored_formatted_text formatted = {0};
    litryn_authored_formatted_text sides[2] = {0};
    litryn_authored_correction_side correction[2] = {0};
    size_t interior_start = 0;
    size_t interior_end = 0;
    status =
        litryn_edit_content_interior(r, scope, &interior_start, &interior_end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START)
    {
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, scope.content, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (info.child_count || !litryn_authored_handle_equal(r->target, scope.content))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            goto done;
        }
        litryn_authored_paragraph_gap gap;
        status = litryn_authored_content_gap_query(r, scope, 0, &gap, &capability, &planned);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (gap.slot_count != 1 || gap.slot || r->selection.start != gap.position ||
            r->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
            r->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        if (action == LITRYN_AUTHORED_CONTENT_BREAK)
        {
            status = litryn_edit_position_marker(allocator, r, gap.position, work, &plan,
                                                 &disposition, &capability, &work);
        }
        else if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
        {
            status = litryn_authored_paragraph_position_plan_create(
                allocator, r, false, &plan, &disposition, &capability, &planned);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, planned);
            }
        }
        else
        {
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
        }
        goto finalize;
    }
    if (r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE &&
        (action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD ||
         action == LITRYN_AUTHORED_CONTENT_DELETE_FORWARD))
    {
        /* An empty paragraph of a \block's body goes with its blank line, in that flow. */
        bool flow = false;
        status = litryn_authored_flow_blank_plan(allocator, r, scope,
                                                 action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD,
                                                 &flow, &plan, &disposition, &capability, &planned);
        if (status == LITRYN_OK && flow)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
            goto finalize;
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        litryn_authored_origin marker;
        status = litryn_authored_content_blankline_query(allocator, r, scope, &marker, &capability,
                                                         &planned);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (r->selection.start != marker.start ||
            r->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
            r->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        if (action == LITRYN_AUTHORED_CONTENT_BREAK || action == LITRYN_AUTHORED_CONTENT_REPLACE)
        {
            status = litryn_authored_paragraph_position_plan_create(
                allocator, r, action == LITRYN_AUTHORED_CONTENT_BREAK, &plan, &disposition,
                &capability, &planned);
        }
        else
        {
            litryn_authored_text_edit_request deletion = *r;
            deletion.replacement = NULL;
            status = litryn_authored_paragraph_correction_stage(
                allocator, &deletion,
                action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD
                    ? LITRYN_AUTHORED_CORRECTION_BACKWARD
                    : LITRYN_AUTHORED_CORRECTION_FORWARD,
                NULL, correction, &plan, &disposition, &capability, &planned);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
        }
        goto finalize;
    }
    if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_edit_find_scoped_text_context(r, allocator, &scope, &text, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (!litryn_edit_selection_valid(&text, r->selection))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(r->result, scope.content, &info);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    litryn_authored_handle paragraph = litryn_authored_handle_null();
    size_t selected = SIZE_MAX;
    for (size_t i = 0; i < info.child_count; ++i)
    {
        if (work.authored_records_inspected >= scope.records)
        {
            status = LITRYN_ERROR_LIMIT;
            goto done;
        }
        ++work.authored_records_inspected;
        litryn_authored_handle child;
        litryn_authored_origin origin;
        status = litryn_authored_result_child(r->result, scope.content, i, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &origin);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (origin.start == text.paragraph_start)
        {
            paragraph = child;
            selected = i;
            break;
        }
    }
    if (selected == SIZE_MAX)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    const litryn_authored_paragraph_text_request query = {.source = r->source,
                                                          .syntax = r->syntax,
                                                          .result = r->result,
                                                          .source_id = r->source_id,
                                                          .expected_revision = r->expected_revision,
                                                          .expected_length = r->expected_length,
                                                          .paragraph = paragraph,
                                                          .text = r->target,
                                                          .selection = r->selection};
    if (r->selection.length)
    {
        status = litryn_edit_scoped_range_break_plan(allocator, &query, &scope, r->line_ending,
                                                     &plan, &disposition, &capability, &planned);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
        }
        goto finalize;
    }
    status = litryn_edit_scoped_formatted_text_query(allocator, &query, &scope, &formatted,
                                                     &capability, &planned);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (formatted.visible_start >= formatted.visible_end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    if (atom)
    {
        bool found = false;
        const size_t events = litryn_authored_profile_projection_event_count(formatted.projection);
        for (size_t i = 0; i < events && !found; ++i)
        {
            litryn_authored_profile_event event;
            status = litryn_authored_profile_projection_event(formatted.projection, i, &event);
            ++work.profile_events_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            found = event.kind == LITRYN_AUTHORED_PROFILE_ATOM;
        }
        /* A paragraph holding a span (a \\format or \\color, which a whole
         * projection refuses): Enter splits one around the caret (plan_formatted_break). */
        const size_t spans = litryn_authored_profile_projection_context_count(formatted.projection);
        for (size_t i = 0; i < spans && !found; ++i)
        {
            litryn_authored_profile_context context;
            status = litryn_authored_profile_projection_context(formatted.projection, i, &context);
            ++work.profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            litryn_authored_edit_capability header = LITRYN_AUTHORED_EDIT_CAPABLE;
            size_t header_end = 0;
            status = litryn_edit_span_scope_header(&query, context, &found, &header_end, NULL,
                                                   &work, &header);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        /* A window reads a heading, an item, a caption or a cell as its text's container, whose
         * text Enter does not split (it refuses there with no object): never here either. A
         * heading written in the paragraph's source beside the caret's text, no blank line
         * between, is no container of it: it ends the paragraph before it and starts the one
         * after it (LANGUAGE "Blocks inside a paragraph"), so the text beside it is a paragraph
         * of its own, which a whole projection, reading the heading as a scope, refuses. */
        const size_t contexts =
            litryn_authored_profile_projection_context_count(formatted.projection);
        bool beside = false, held = false;
        for (size_t i = 0; i < contexts && !held; ++i)
        {
            litryn_authored_profile_context context;
            status = litryn_authored_profile_projection_context(formatted.projection, i, &context);
            ++work.profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (context.kind != LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
            {
                continue;
            }
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, context.owner, &construct);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const litryn_authored_core_form core = construct.core_form;
            const bool container =
                core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_LIST ||
                core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_FIGURE ||
                core == LITRYN_AUTHORED_CORE_CAPTION || core == LITRYN_AUTHORED_CORE_TABLE ||
                core == LITRYN_AUTHORED_CORE_ROW || core == LITRYN_AUTHORED_CORE_CELL;
            if (!container)
            {
                continue;
            }
            litryn_authored_origin whole;
            status = litryn_edit_node_whole(r->result, context.owner, &whole);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const bool holds = !whole.source_entry && whole.start < r->selection.start &&
                               r->selection.start < whole.start + whole.length;
            held = holds || core != LITRYN_AUTHORED_CORE_HEADING;
            beside = beside || !held;
        }
        found = !held && (found || beside);
        if (!found)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            goto done;
        }
        /* The paragraph's visible extent holds its atoms: a caret before one ending the
         * paragraph, or after one starting it, is inside the paragraph, not at its edge. */
        for (size_t i = 0; i < formatted.block.event_count; ++i)
        {
            litryn_authored_profile_event event;
            status = litryn_authored_profile_projection_event(
                formatted.projection, formatted.block.first_event + i, &event);
            ++work.profile_events_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (event.kind != LITRYN_AUTHORED_PROFILE_ATOM)
            {
                continue;
            }
            litryn_authored_origin whole;
            status = litryn_edit_node_whole(r->result, event.owner, &whole);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (whole.length && whole.start < formatted.visible_start)
            {
                formatted.visible_start = whole.start;
            }
            if (whole.length && whole.start + whole.length > formatted.visible_end)
            {
                formatted.visible_end = whole.start + whole.length;
            }
        }
    }
    if (action == LITRYN_AUTHORED_CONTENT_BREAK)
    {
        /* A \\block or \\quote written beside other text in its source paragraph: its body's
         * first and last text are paragraph edges too. */
        size_t body_edge = SIZE_MAX;
        bool body_start = false;
        if (r->selection.start != formatted.visible_start &&
            r->selection.start != formatted.visible_end)
        {
            status = block_body_edge(r, r->selection.start, &body_edge, &body_start, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        if (r->selection.start == formatted.visible_start ||
            r->selection.start == formatted.visible_end || body_edge != SIZE_MAX)
        {
            const bool at_start =
                body_edge != SIZE_MAX ? body_start : r->selection.start == formatted.visible_start;
            size_t position = at_start ? formatted.paragraph.start
                                       : formatted.paragraph.start + formatted.paragraph.length;
            /* Text inside a \\block stays inside it (LANGUAGE §6): the new paragraph goes
             * just within the innermost block holding this edge. */
            size_t inner = SIZE_MAX;
            status = inner_block_edge(r->syntax, r->source, r->expected_revision,
                                      at_start || !r->selection.start ? r->selection.start
                                                                      : r->selection.start - 1,
                                      at_start, &inner, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            /* A paragraph of the block's body other than its first or last: the new paragraph
             * goes beside it, where the blank line parts it from its neighbour. */
            if (status == LITRYN_OK)
            {
                const size_t paragraph_end = formatted.paragraph.start + formatted.paragraph.length;
                size_t local = SIZE_MAX;
                status = inner_paragraph_edge(
                    r, at_start && inner != SIZE_MAX ? inner : formatted.paragraph.start,
                    !at_start && inner != SIZE_MAX ? inner : paragraph_end, r->selection.start,
                    at_start, &local, &work);
                if (status == LITRYN_OK && local != SIZE_MAX)
                {
                    inner = local;
                }
                /* A paragraph beside a \\quote or \\block written in its source paragraph, the
                 * block's paragraphs on that side: the new paragraph goes at this one's edge. */
                const size_t blocks =
                    litryn_authored_profile_projection_block_count(formatted.projection);
                for (size_t b = 0; status == LITRYN_OK && inner == SIZE_MAX && b < blocks; ++b)
                {
                    litryn_authored_profile_block other;
                    status =
                        litryn_authored_profile_projection_block(formatted.projection, b, &other);
                    if (status == LITRYN_OK && other.first_event == formatted.block.first_event &&
                        (at_start ? b > 0 : b + 1 < blocks))
                    {
                        inner = at_start ? formatted.visible_start : formatted.visible_end;
                    }
                }
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (inner != SIZE_MAX && inner >= formatted.paragraph.start &&
                inner <= formatted.paragraph.start + formatted.paragraph.length)
            {
                /* An empty paragraph on the inner side of the block's brace: the marker, then a
                 * blank line before the text at its start, or a blank line, then the marker,
                 * after the text at its end. */
                static const unsigned char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
                const unsigned char *ending;
                size_t ending_length;
                litryn_edit_single_line_ending_bytes(r->line_ending, &ending, &ending_length);
                unsigned char bytes[sizeof(marker) + 8];
                size_t n = 0, caret = 0;
                if (!at_start)
                {
                    memcpy(bytes, ending, ending_length);
                    memcpy(bytes + ending_length, ending, ending_length);
                    n = caret = 2 * ending_length;
                }
                memcpy(bytes + n, marker, sizeof(marker) - 1);
                n += sizeof(marker) - 1;
                if (at_start)
                {
                    memcpy(bytes + n, ending, ending_length);
                    memcpy(bytes + n + ending_length, ending, ending_length);
                    n += 2 * ending_length;
                }
                status =
                    litryn_edit_end_atoms_at(r->source, r->expected_revision, r->expected_length,
                                             inner, bytes, &n, NULL, &work);
                if (status != LITRYN_OK)
                {
                    goto finalize;
                }
                status = litryn_authored_plan_single(
                    allocator,
                    (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                                 r->expected_length},
                    inner, inner, bytes, n, caret, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, &plan,
                    &disposition, &capability, &work);
                if (status == LITRYN_OK && plan)
                {
                    litryn_authored_edit_post_selection *post =
                        &litryn_authored_plan_draft_get(plan)->post_selection;
                    post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
                    post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                    if (at_start)
                    {
                        status = caret_retained(plan, r->selection.start,
                                                LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
                    }
                }
                goto finalize;
            }
            /* At a paragraph's end before another, the marker goes after the line endings
             * written between them, which stay as they are: a line ending past the blank line
             * then stays with the paragraph before, and Backspace takes back exactly what Enter
             * wrote (`for⏎⏎⏎each` → `for⏎⏎⏎\blankline⏎⏎each`). */
            for (size_t at = position; !at_start && status == LITRYN_OK && at < r->expected_length;
                 ++at)
            {
                unsigned char byte;
                status = litryn_source_copy(r->source, r->expected_revision, at, 1, &byte);
                ++work.source_bytes_copied;
                ++work.context_bytes_inspected;
                if (status != LITRYN_OK || byte == '}' || byte == '-')
                {
                    break;
                }
                if (byte == '\n' || byte == '\r')
                {
                    continue;
                }
                if (byte != ' ' && byte != '\t')
                {
                    /* After the last line ending before the next paragraph's first line. */
                    size_t last = at;
                    while (last > position)
                    {
                        unsigned char before;
                        status = litryn_source_copy(r->source, r->expected_revision, last - 1, 1,
                                                    &before);
                        ++work.source_bytes_copied;
                        if (status != LITRYN_OK || before == '\n' || before == '\r')
                        {
                            break;
                        }
                        --last;
                    }
                    position = last;
                    break;
                }
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            status = litryn_edit_position_marker(allocator, r, position, work, &plan, &disposition,
                                                 &capability, &work);
            if (status == LITRYN_OK && plan && at_start)
            {
                status = caret_retained(plan, r->selection.start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
            }
            goto finalize;
        }
        bool left_populated = false, right_populated = false;
        status = populated_interval(r, &formatted, scope, interior_start, r->selection.start, &work,
                                    &left_populated);
        if (status == LITRYN_OK)
        {
            status = populated_interval(r, &formatted, scope, r->selection.start, interior_end,
                                        &work, &right_populated);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!left_populated || !right_populated)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_SIDE;
            goto done;
        }
        const break_request split = {.source = r->source,
                                     .syntax = r->syntax,
                                     .result = r->result,
                                     .source_id = r->source_id,
                                     .expected_revision = r->expected_revision,
                                     .expected_length = r->expected_length,
                                     .paragraph = paragraph,
                                     .text = r->target,
                                     .caret = r->selection,
                                     .line_ending = r->line_ending};
        status = paragraph_break_plan(allocator, &split, &scope, &plan, &disposition, &capability,
                                      &planned);
    }
    else
    {
        const bool backward = action == LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD;
        if (r->selection.start == (backward ? formatted.visible_start : formatted.visible_end))
        {
            /* A paragraph of a \block's body joins its neighbour there, in the same flow. */
            bool flow = false;
            status = litryn_authored_flow_join_plan(allocator, r, scope, backward, &flow, &plan,
                                                    &disposition, &capability, &planned);
            if (status == LITRYN_OK && flow)
            {
                status = litryn_edit_include_edit_measurement(&work, planned);
                goto finalize;
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        if (r->selection.start != (backward ? formatted.visible_start : formatted.visible_end))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        const litryn_authored_correction_text retained = {paragraph, r->target, r->selection.start};
        bool joined = false;
        status = edge_join(allocator, r, scope, paragraph, selected, info.child_count, backward,
                           &retained, sides, correction, &plan, &disposition, &capability, &planned,
                           &joined);
        if (status == LITRYN_OK && !joined && disposition == LITRYN_AUTHORED_EDIT_NOOP)
        {
            /* A no-op only at the Content's own edge, nothing but whitespace between: a
             * paragraph a \block holds is not its Content's first or last. */
            bool white = false, newline = false;
            status = litryn_edit_whitespace_source_range(
                r->source, r->expected_revision, backward ? interior_start : formatted.visible_end,
                backward ? formatted.visible_start : interior_end, true, &white, &newline, &work);
            if (status == LITRYN_OK && !white)
            {
                disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            }
        }
        if (status == LITRYN_OK && !joined)
        {
            /* An empty paragraph beside went (its correction keeps its own sides), or the key
             * changes nothing. */
            status = litryn_edit_include_edit_measurement(&work, planned);
            goto finalize;
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    if (action != LITRYN_AUTHORED_CONTENT_BREAK)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            bool populated = false;
            status = populated_interval(r, &sides[i], scope, interior_start, interior_end, &work,
                                        &populated);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (!populated)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_SIDE;
                goto done;
            }
        }
    }
finalize:
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    status = plan_within(plan, interior_start, interior_end, &capability);
done:
    litryn_edit_destroy_text_context(allocator, &text);
    litryn_authored_profile_projection_destroy(formatted.projection);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
        litryn_authored_profile_projection_destroy(correction[i].projection);
    }
    if (status == LITRYN_OK && !work_within(&work, scope))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        if (status != LITRYN_OK)
        {
            return status;
        }
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_work);
    }
    if (plan)
    {
        litryn_authored_plan_draft_get(plan)->measurement = work;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_work)
    {
        *out_work = work;
    }
    return LITRYN_OK;
}
