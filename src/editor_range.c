#include "editor_range.h"

litryn_result
litryn_editor_range_certify(const litryn_source *source, litryn_u64 revision,
                            const litryn_authored_result *result, litryn_authored_handle first_text,
                            const litryn_authored_format_range *range, bool document_range,
                            litryn_editor_range_operation operation, const void *payload,
                            size_t payload_length, litryn_authored_edit_capability *out_capability,
                            litryn_editor_range_measurement *out_work)
{
    if (!source || !result || !range || !out_capability || !out_work ||
        (!payload && payload_length) || operation < LITRYN_EDITOR_RANGE_CERTIFY ||
        operation > LITRYN_EDITOR_RANGE_REPLACE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool deletion = operation == LITRYN_EDITOR_RANGE_DELETE;
    const bool replacement = operation == LITRYN_EDITOR_RANGE_REPLACE;
    const bool document_deletion = deletion && document_range;
    litryn_result status = LITRYN_OK;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_editor_range_measurement measured = {0};
    litryn_editor_delete_pass_measurement *boundaries = &measured.boundaries;
    for (size_t i = 0; i < litryn_authored_format_range_count(range); ++i)
    {
        const litryn_authored_formatted_text *paragraph;
        size_t start;
        size_t end;
        status = litryn_authored_format_range_paragraph(range, i, &paragraph, &start, &end);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!paragraph->projection)
        {
            continue; /* A \\verbatim taken whole: no place in its text to prove. */
        }
        bool valid = false;
        litryn_editor_delete_pass_measurement unicode;
        if (deletion && !document_deletion)
        {
            const litryn_authored_delete_domain domain = {
                .start = paragraph->paragraph.start,
                .end = paragraph->paragraph.start + paragraph->paragraph.length,
                .suppressed_prefix = paragraph->visible_start - paragraph->paragraph.start,
                .suppressed_suffix = paragraph->paragraph.start + paragraph->paragraph.length -
                                     paragraph->visible_end,
                .projection = paragraph->projection};
            litryn_editor_delete_selection candidate;
            status = litryn_editor_delete_validate_range(source, revision, result, first_text,
                                                         domain, start, end, &candidate, &unicode);
            if (status == LITRYN_OK && candidate.outcome == LITRYN_EDITOR_DELETE_SELECTED)
            {
                status =
                    litryn_editor_delete_survivors(source, revision, result, first_text, domain,
                                                   candidate, &candidate, &measured.surviving);
                valid = status == LITRYN_OK && candidate.outcome == LITRYN_EDITOR_DELETE_SELECTED;
            }
            measured.state_bytes = litryn_editor_delete_state_bytes();
        }
        else if (start == end)
        {
            litryn_editor_boundary_outcome outcome;
            size_t position;
            status = litryn_editor_boundary_query(
                source, revision, paragraph->projection, paragraph->visible_start,
                paragraph->visible_end, start, false, true, &outcome, &position, &unicode);
            valid =
                status == LITRYN_OK && outcome == LITRYN_EDITOR_BOUNDARY_FOUND && position == start;
        }
        else
        {
            status = litryn_editor_boundary_validate_range(
                source, revision, paragraph->projection, paragraph->visible_start,
                paragraph->visible_end, start, end, &valid, &unicode);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
#define ADD_FORMAT_WORK(field) \
    if (unicode.field > SIZE_MAX - boundaries->field) \
    { \
        status = LITRYN_ERROR_OVERFLOW; \
        goto done; \
    } \
    boundaries->field += unicode.field
        ADD_FORMAT_WORK(bytes_decoded);
        ADD_FORMAT_WORK(spans_visited);
        ADD_FORMAT_WORK(fragments_visited);
        ADD_FORMAT_WORK(scalars_emitted);
        ADD_FORMAT_WORK(boundary_calls);
#undef ADD_FORMAT_WORK
        if (!valid)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    if (document_deletion && litryn_authored_format_range_count(range) != 0)
    {
        const litryn_authored_formatted_text *edges[2];
        size_t starts[2];
        size_t ends[2];
        for (size_t side = 0; side < 2; ++side)
        {
            status = litryn_authored_format_range_paragraph(
                range, side ? litryn_authored_format_range_count(range) - 1 : 0, &edges[side],
                &starts[side], &ends[side]);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        bool valid;
        status = litryn_editor_delete_validate_document_seam(
            source, revision, edges[0], starts[0], edges[1], ends[1], &valid, &measured.surviving);
        measured.state_bytes = litryn_editor_delete_state_bytes();
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!valid)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    if (replacement && document_range)
    {
        const litryn_authored_formatted_text *edges[2];
        size_t starts[2];
        size_t ends[2];
        for (size_t side = 0; side < 2; ++side)
        {
            status = litryn_authored_format_range_paragraph(
                range, side ? litryn_authored_format_range_count(range) - 1 : 0, &edges[side],
                &starts[side], &ends[side]);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        bool valid;
        status = litryn_editor_boundary_validate_replacement(
            source, revision, edges[0], starts[0], edges[1], ends[1], payload, payload_length,
            &valid, &measured.replacement);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!valid)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
done:
    if (status == LITRYN_OK)
    {
        *out_capability = capability;
        *out_work = measured;
    }
    return status;
}
