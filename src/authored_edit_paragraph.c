#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_structure.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "syntax_internal.h"
#include <string.h>

static litryn_authored_text_edit_request
text_request_for_split(const litryn_authored_paragraph_split_request *request)
{
    const litryn_authored_text_edit_request text = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = request->text,
        .selection = request->selection,
        .replacement = NULL,
        .replacement_length = 0,
    };
    return text;
}

/* Both callers validate the request's exact source/result association, acquire
 * paragraph with litryn_edit_find_paragraph_context, selected_index with
 * litryn_edit_paragraph_children, and text with litryn_edit_find_text_context for the same
 * Paragraph/Text request. These caller-owned contexts are borrowed only during this synchronous
 * operation; no mutation/publication intervenes. MIDDLE classification does not replace
 * split-specific selection, nonempty-side, trivia or shielding checks here.
 * The finalizer copies the payload; the returned plan borrows no context data. */
static litryn_result plan_ordinary_split_from_context(
    litryn_allocator allocator, const litryn_authored_paragraph_split_request *request,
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
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){.source = request->source,
                                     .source_id = request->source_id,
                                     .expected_revision = request->expected_revision,
                                     .expected_length = request->expected_length},
        analysis.selection_start, analysis.selection_end, candidate, at, separator_length,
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

litryn_result litryn_authored_paragraph_split_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_split_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_content_scope *content_scope = NULL;
    litryn_edit_text_context text = {0};
    litryn_edit_paragraph_context paragraph = {0};
    litryn_authored_handle first = {0};
    litryn_authored_handle last = {0};
    litryn_authored_kind first_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_kind last_kind = LITRYN_AUTHORED_DOCUMENT;
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t selected_index = 0;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        request->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        request->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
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
    status = litryn_edit_find_scoped_paragraph_context(request->syntax, request->result,
                                                       request->paragraph, content_scope,
                                                       &paragraph, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_paragraph_children(request->result, &paragraph, request->text, true,
                                            &first, &first_kind, &last, &last_kind, &selected_index,
                                            &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    {
        const litryn_authored_text_edit_request text_request = text_request_for_split(request);
        status = litryn_edit_find_scoped_text_context(&text_request, allocator, content_scope,
                                                      &text, &measurement, &capability);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = plan_ordinary_split_from_context(allocator, request, &paragraph, &text, selected_index,
                                              measurement, out_plan, out_disposition,
                                              out_capability, out_measurement);
done:
    litryn_edit_destroy_text_context(allocator, &text);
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

/* Fixed scopes are source envelopes, never independently split Paragraphs. */
static litryn_result plan_formatted_break(litryn_allocator allocator,
                                          const litryn_authored_paragraph_break_request *request,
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
        if (content_scope)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        const bool start = caret == formatted.visible_start;
        if (start)
        {
            static const unsigned char marker[] = "\\blankline{}";
            status = litryn_edit_position_plan(allocator, &text_request, formatted.paragraph.start,
                                               formatted.paragraph.start, marker,
                                               sizeof(marker) - 1, false, work, out_plan,
                                               out_disposition, out_capability, out_measurement);
            if (status == LITRYN_OK && *out_plan != NULL)
            {
                size_t post;
                status = litryn_authored_plan_map_retained(*out_plan, caret, &post);
                if (status == LITRYN_OK)
                {
                    litryn_authored_plan_draft_get((*out_plan))->post_selection.start = post;
                    litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
                        LITRYN_AUTHORED_EDIT_POST_TEXT;
                    litryn_authored_plan_draft_get((*out_plan))->post_selection.start_affinity =
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                    litryn_authored_plan_draft_get((*out_plan))->post_selection.end_affinity =
                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                }
            }
        }
        else
        {
            status = litryn_edit_position_after(
                allocator, &text_request, formatted.paragraph.start + formatted.paragraph.length,
                work, out_plan, out_disposition, out_capability, out_measurement);
        }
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
    /* An absorbed whitespace run is replaced in place; it may not touch the
     * delimiters of the scope that holds it. */
    const bool absorbed = analysis.selection_start != caret || analysis.selection_end != caret;
    if (absorbed && formatted.context != formatted.block.root_context)
    {
        litryn_authored_profile_context scope;
        status = litryn_authored_profile_projection_context(formatted.projection, formatted.context,
                                                            &scope);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (analysis.selection_start == scope.open_origin.start + scope.open_origin.length ||
            analysis.selection_end == scope.close_origin.start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            goto done;
        }
    }
    /* Presentation ownership survives the inserted separator. Only source text
     * newly exposed at a physical line start needs the existing escape proof. */
    size_t seam = caret;
    size_t index = absorbed ? formatted.block.root_context : formatted.context;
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
        const unsigned char *opening;
        size_t length;
        status = litryn_edit_fixed_scope_header(&association, scope, &opening, &length, &work,
                                                &capability);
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
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_line_ending_bytes(request->line_ending, &separator, &separator_length);
    capacity = separator_length;
    status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    memcpy(payload, separator, separator_length);
    size_t at = separator_length;
    size_t post_offset = separator_length;
    if (seam < caret)
    {
        post_offset += caret - seam;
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
    work.paragraph_break_route = LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE;
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        absorbed ? analysis.selection_start : seam, absorbed ? analysis.selection_end : seam,
        payload, at, post_offset, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan, out_disposition,
        out_capability, out_measurement);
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

/* The innermost \\block around `position` within a paragraph's syntax: where a new paragraph at
 * its start (`start`) or end goes so that it stays inside the block (LANGUAGE_12 §6). SIZE_MAX
 * when no block holds the position. */
static litryn_result inner_block_edge(const litryn_syntax_tree *syntax, const litryn_source *source,
                                      litryn_u64 revision, size_t position, size_t paragraph,
                                      bool start, size_t *out,
                                      litryn_authored_edit_measurement *measurement)
{
    *out = SIZE_MAX;
    size_t entry;
    litryn_result status = litryn_edit_leaf_at(syntax, position, &entry, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (; entry != LITRYN_SYNTAX_NONE && entry != paragraph;
         entry = litryn_syntax_parent_entry(syntax, entry))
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
        if (memcmp(head, "\\block(", sizeof(head)))
        {
            continue;
        }
        const size_t content = litryn_edit_record_start(syntax, entry);
        *out = start ? content + 1 : content + record->as.node.length - 1;
        return LITRYN_OK;
    }
    return LITRYN_OK;
}

static litryn_result scoped_paragraph_break_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_break_request *request,
    const litryn_authored_content_scope *content_scope, litryn_authored_text_edit_plan **out_plan,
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
    bool hard_break_projection = false;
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
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            status = litryn_edit_paragraph_children(request->result, &paragraph, request->text,
                                                    true, &first, &first_kind, &last, &last_kind,
                                                    &selected_index, &measurement, &capability);
        }
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION)
        {
            /* Direct-child lookup missed: only the checked fixed-scope model
             * may establish a descendant Text. The direct split API is unchanged. */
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
    hard_break_projection = text.hard_break_projection;
    if (start || end)
    {
        if (content_scope)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        const litryn_authored_text_edit_request position = {
            .source = request->source,
            .syntax = request->syntax,
            .result = request->result,
            .source_id = request->source_id,
            .expected_revision = request->expected_revision,
            .expected_length = request->expected_length,
            .line_ending = request->line_ending};
        measurement.paragraph_break_route =
            start ? LITRYN_AUTHORED_PARAGRAPH_BREAK_START : LITRYN_AUTHORED_PARAGRAPH_BREAK_END;
        size_t inner = SIZE_MAX;
        status = inner_block_edge(request->syntax, request->source, request->expected_revision,
                                  start ? request->caret.start
                                        : (request->caret.start ? request->caret.start - 1 : 0),
                                  paragraph.syntax_entry, start, &inner, &measurement);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (inner != SIZE_MAX)
        {
            /* Inside the \\block holding this text: the new paragraph keeps its style. */
            static const unsigned char marker[] = "\\blankline{}";
            status = litryn_edit_position_plan(
                allocator, &position, inner, inner, marker, sizeof(marker) - 1, false,
                (litryn_authored_edit_measurement){0}, &component_plan, &component_disposition,
                &component_capability, &component_measurement);
        }
        else if (start)
        {
            static const unsigned char marker[] = "\\blankline{}";
            status = litryn_edit_position_plan(
                allocator, &position, paragraph.origin.start, paragraph.origin.start, marker,
                sizeof(marker) - 1, false, (litryn_authored_edit_measurement){0}, &component_plan,
                &component_disposition, &component_capability, &component_measurement);
        }
        else
        {
            status = litryn_edit_position_after(
                allocator, &position, paragraph.origin.start + paragraph.origin.length,
                (litryn_authored_edit_measurement){0}, &component_plan, &component_disposition,
                &component_capability, &component_measurement);
        }
    }
    else
    {
        measurement.paragraph_break_route = LITRYN_AUTHORED_PARAGRAPH_BREAK_MIDDLE;
        const litryn_authored_paragraph_split_request split = {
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
            allocator, &split, &paragraph, &text, selected_index,
            (litryn_authored_edit_measurement){0}, &component_plan, &component_disposition,
            &component_capability, &component_measurement);
    }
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
    if (start)
    {
        size_t mapped;
        status = litryn_authored_plan_map_retained(component_plan, request->caret.start, &mapped);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_plan_draft_get(component_plan)->post_selection.start = mapped;
        litryn_authored_plan_draft_get(component_plan)->post_selection.length = 0;
        litryn_authored_plan_draft_get(component_plan)->post_selection.start_affinity =
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        litryn_authored_plan_draft_get(component_plan)->post_selection.end_affinity =
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    litryn_authored_plan_draft_get(component_plan)->measurement = measurement;
    if (!hard_break_projection && (!start && !end))
    {
        litryn_authored_plan_draft_get(component_plan)->paragraph_break_result = request->result;
        litryn_authored_plan_draft_get(component_plan)->paragraph_break_owner = request->paragraph;
    }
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

static bool syntax_paragraph_gap_supported(const litryn_syntax_tree *syntax, size_t owner,
                                           size_t left, size_t right,
                                           litryn_authored_edit_measurement *measurement)
{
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
            record->as.node.kind != LITRYN_SYNTAX_BLANK_LINE ||
            litryn_syntax_parent_entry(syntax, entry) != owner || record->as.node.entries == 0 ||
            record->as.node.entries > right - entry)
        {
            return false;
        }
        entry += record->as.node.entries;
    }
    return entry == right;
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

static litryn_authored_text_edit_request
text_request_for_join(const litryn_authored_paragraph_join_request *request,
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

/* Suppressed exterior formatting is not a surviving logical separator. Remove
 * only its proved whitespace fragments, retaining every scope delimiter and atom.
 * Immediate source joins with ambiguous literal syntax conservatively refuse. */
static litryn_result visible_join_plan(litryn_allocator allocator,
                                       const litryn_authored_paragraph_join_request *r,
                                       const litryn_authored_formatted_text sides[2],
                                       size_t left_end, size_t right_start,
                                       litryn_authored_edit_measurement work,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t capacity = 1;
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
    for (size_t side = 0; side < 2; ++side)
    {
        if (side == 1)
        {
            status = join_remove(edits, &count, left_end, right_start);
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
            status = litryn_authored_profile_projection_context(projection, i, &scope);
            if (status == LITRYN_OK)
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
            status = join_remove(edits, &count, a, b);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
    }
    status = litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    /* Map the content-side boundary through the actual staged transaction.
     * A shield at/after it is not a character inserted before the caret. */
    const size_t old_post = sides[0].visible_end;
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

static litryn_result paragraph_join_plan(litryn_allocator allocator,
                                         const litryn_authored_paragraph_join_request *request,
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
    litryn_edit_text_context left_text = {0};
    litryn_edit_text_context right_text = {0};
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
    size_t selected = 0;
    size_t left_end;
    size_t right_start;
    size_t gap_length = 0;
    size_t edit_start;
    size_t edit_end;
    size_t caret_prefix = 0;
    const unsigned char separator_byte = ' ';
    const unsigned char *insert = NULL;
    size_t insert_length = 0;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        request->separator < LITRYN_AUTHORED_EDIT_JOIN_NONE ||
        request->separator > LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE)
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
    if (left_paragraph.owner_entry != right_paragraph.owner_entry ||
        left_paragraph.syntax_entry >= right_paragraph.syntax_entry ||
        !syntax_paragraph_gap_supported(request->syntax, left_paragraph.owner_entry,
                                        left_paragraph.syntax_entry, right_paragraph.syntax_entry,
                                        &measurement))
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
    if (sides == NULL && request->separator == LITRYN_AUTHORED_EDIT_JOIN_NONE &&
        (left_last_kind != LITRYN_AUTHORED_TEXT || right_first_kind != LITRYN_AUTHORED_TEXT))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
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
    if (!whitespace_gap(gap, gap_length))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    if (sides != NULL)
    {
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
        litryn_authored_paragraph_gap placement = {.body = body,
                                                   .slot_count = info.child_count + 1};
        const litryn_authored_text_edit_request located =
            text_request_for_join(request, request->right);
        status = litryn_edit_position_slot(&located, &placement, right_paragraph.origin.start,
                                           &measurement);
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
        status = visible_join_plan(allocator, request, sides, left_end, right_start, measurement,
                                   out_plan, out_disposition, out_capability, out_measurement);
        goto done;
    }
    if (left_last_kind == LITRYN_AUTHORED_TEXT)
    {
        const litryn_authored_text_edit_request text_request =
            text_request_for_join(request, left_last);
        status = litryn_edit_find_scoped_text_context(&text_request, allocator, content_scope,
                                                      &left_text, &measurement, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (left_text.paragraph_entry != left_paragraph.syntax_entry || left_text.end != left_end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    if (right_first_kind == LITRYN_AUTHORED_TEXT)
    {
        const litryn_authored_text_edit_request text_request =
            text_request_for_join(request, right_first);
        status = litryn_edit_find_scoped_text_context(&text_request, allocator, content_scope,
                                                      &right_text, &measurement, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (right_text.paragraph_entry != right_paragraph.syntax_entry ||
            right_text.start != right_start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    edit_start = left_end;
    edit_end = right_start;
    insert =
        request->separator == LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE ? &separator_byte : NULL;
    insert_length = request->separator == LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE ? 1 : 0;
    caret_prefix = insert_length;
    const bool left_horizontal =
        left_last_kind == LITRYN_AUTHORED_TEXT &&
        litryn_edit_ordinary_whitespace_at(&left_text, left_end, true, NULL, &measurement);
    const bool right_horizontal =
        right_first_kind == LITRYN_AUTHORED_TEXT &&
        litryn_edit_ordinary_whitespace_at(&right_text, right_start, false, NULL, &measurement);
    if (insert_length != 0 && (left_horizontal || right_horizontal))
    {
        insert = (const unsigned char *)"\\space{}";
        insert_length = caret_prefix = 8;
    }
    else if (insert_length == 0 && left_horizontal && right_horizontal)
    {
        (void)litryn_edit_ordinary_whitespace_at(&right_text, right_start, false, &edit_end,
                                                 &measurement);
        insert = (const unsigned char *)"\\space{}";
        insert_length = 8;
        caret_prefix = 0;
    }
    {
        const litryn_authored_plan_edit joined = {edit_start, edit_end - edit_start, insert,
                                                  insert_length};
        bool shield = false;
        status = litryn_edit_comment_join(request->source, request->syntax, &joined, 1, 0, &shield,
                                          &measurement, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    status = litryn_edit_validate_generated_command_boundary(
        request->source, request->syntax, right_paragraph.syntax_entry, edit_end, insert,
        insert_length, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){.source = request->source,
                                     .source_id = request->source_id,
                                     .expected_revision = request->expected_revision,
                                     .expected_length = request->expected_length},
        edit_start, edit_end, insert, insert_length, caret_prefix, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        measurement, out_plan, out_disposition, out_capability, out_measurement);
done:
    if (gap != NULL)
    {
        litryn_deallocate(allocator, gap, gap_length, 1);
    }
    litryn_edit_destroy_text_context(allocator, &left_text);
    litryn_edit_destroy_text_context(allocator, &right_text);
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

litryn_result litryn_authored_paragraph_join_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_join_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return paragraph_join_plan(allocator, request, NULL, NULL,
                               (litryn_authored_edit_measurement){0}, out_plan, out_disposition,
                               out_capability, out_measurement);
}

static litryn_result scoped_paragraph_join_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_join_request *request,
    const litryn_authored_content_scope *content_scope, litryn_authored_formatted_text out_sides[2],
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_sides == NULL ||
        out_plan == NULL || out_disposition == NULL || out_capability == NULL ||
        request->separator != LITRYN_AUTHORED_EDIT_JOIN_NONE)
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
    if (plan != NULL && disposition == LITRYN_AUTHORED_EDIT_PREPARED)
    {
        litryn_authored_plan_draft *draft = litryn_authored_plan_draft_get(plan);
        draft->region_result = request->result;
        draft->region =
            (litryn_authored_paragraph_region){.syntax_identity = request->syntax,
                                               .publication = request->syntax->publication,
                                               .owners = {request->left, request->right},
                                               .old_count = 2,
                                               .new_count = 1};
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

litryn_result litryn_authored_paragraph_break_plan_create(
    litryn_allocator allocator, const litryn_authored_paragraph_break_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return scoped_paragraph_break_plan_create(allocator, request, NULL, out_plan, out_disposition,
                                              out_capability, out_measurement);
}

litryn_result litryn_authored_paragraph_join_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_join_request *request,
    litryn_authored_formatted_text out_sides[2], litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return scoped_paragraph_join_stage(allocator, request, NULL, out_sides, out_plan,
                                       out_disposition, out_capability, out_measurement);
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

litryn_result litryn_authored_content_structure_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *input,
    litryn_authored_content_scope scope, litryn_authored_content_action action,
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
        /* Structure a separator parts from the caret is an opaque neighbour (EDITING_PROFILES). */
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
    if (action == LITRYN_AUTHORED_CONTENT_BREAK)
    {
        if (r->selection.start == formatted.visible_start ||
            r->selection.start == formatted.visible_end)
        {
            const bool at_start = r->selection.start == formatted.visible_start;
            size_t position = at_start ? formatted.paragraph.start
                                       : formatted.paragraph.start + formatted.paragraph.length;
            /* Text inside a \\block stays inside it (LANGUAGE_12 §6): the new paragraph goes
             * just within the innermost block holding this edge. */
            size_t inner = SIZE_MAX;
            status = inner_block_edge(r->syntax, r->source, r->expected_revision,
                                      at_start || !r->selection.start ? r->selection.start
                                                                      : r->selection.start - 1,
                                      LITRYN_SYNTAX_NONE, at_start, &inner, &work);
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
                static const unsigned char marker[] = "\\blankline{}";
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
                }
                goto finalize;
            }
            status = litryn_edit_position_marker(allocator, r, position, work, &plan, &disposition,
                                                 &capability, &work);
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
        const litryn_authored_paragraph_break_request split = {
            .source = r->source,
            .syntax = r->syntax,
            .result = r->result,
            .source_id = r->source_id,
            .expected_revision = r->expected_revision,
            .expected_length = r->expected_length,
            .paragraph = paragraph,
            .text = r->target,
            .caret = r->selection,
            .line_ending = r->line_ending};
        status = scoped_paragraph_break_plan_create(allocator, &split, &scope, &plan, &disposition,
                                                    &capability, &planned);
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
        if (r->selection.start != (backward ? formatted.visible_start : formatted.visible_end) ||
            (backward ? selected == 0 : selected + 1 == info.child_count))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        litryn_authored_handle neighbor;
        status = litryn_authored_result_child(r->result, scope.content,
                                              backward ? selected - 1 : selected + 1, &neighbor);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_node_info neighbor_info;
        status = litryn_authored_result_node(r->result, neighbor, &neighbor_info);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (neighbor_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_text_edit_request deletion = *r;
            deletion.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
            deletion.target = neighbor;
            deletion.replacement = NULL;
            litryn_authored_origin marker;
            status = litryn_authored_content_blankline_query(allocator, &deletion, scope, &marker,
                                                             &capability, &planned);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, planned);
            }
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            deletion.selection =
                (litryn_authored_edit_selection){marker.start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                 LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
            const litryn_authored_correction_text retained = {paragraph, r->target,
                                                              r->selection.start};
            status = litryn_authored_paragraph_correction_stage(
                allocator, &deletion,
                backward ? LITRYN_AUTHORED_CORRECTION_BACKWARD : LITRYN_AUTHORED_CORRECTION_FORWARD,
                &retained, correction, &plan, &disposition, &capability, &planned);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, planned);
            }
            goto finalize;
        }
        const litryn_authored_paragraph_join_request join = {
            .source = r->source,
            .syntax = r->syntax,
            .result = r->result,
            .source_id = r->source_id,
            .expected_revision = r->expected_revision,
            .expected_length = r->expected_length,
            .left = backward ? neighbor : paragraph,
            .right = backward ? paragraph : neighbor,
            .separator = LITRYN_AUTHORED_EDIT_JOIN_NONE};
        status = scoped_paragraph_join_stage(allocator, &join, &scope, sides, &plan, &disposition,
                                             &capability, &planned);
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
    size_t start;
    size_t length;
    status = litryn_authored_text_edit_plan_footprint(plan, &start, &length);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (start < interior_start || start > interior_end || length > interior_end - start)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    }
    /* Check every finalized edit as well as the planner's complete shielding footprint. */
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (edit.start < interior_start || edit.start > interior_end ||
            edit.delete_length > interior_end - edit.start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        }
    }
done:
    litryn_edit_destroy_text_context(allocator, &text);
    litryn_authored_profile_projection_destroy(formatted.projection);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
        litryn_authored_profile_projection_destroy(correction[i].projection);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.syntax_records_inspected > scope.records ||
                                work.profile_contexts_inspected > scope.records ||
                                work.profile_events_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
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
