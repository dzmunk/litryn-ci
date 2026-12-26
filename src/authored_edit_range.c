#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include "command_names.h"
#include "held_text.h"
#include "presentation_value.h"
#include "source_cursor.h"
#include "source_form.h"
#include "syntax_internal.h"
#include "utf8.h"
#include <string.h>

void litryn_authored_format_range_destroy(litryn_authored_format_range *range)
{
    if (range == NULL)
    {
        return;
    }
    for (size_t i = 0; i < range->count; ++i)
    {
        litryn_authored_profile_projection_destroy(range->paragraphs[i].current.projection);
    }
    litryn_deallocate(range->allocator, range, range->allocation_size,
                      alignof(litryn_authored_format_range));
}

size_t litryn_authored_format_range_count(const litryn_authored_format_range *range)
{
    return range == NULL ? 0 : range->count;
}

litryn_result
litryn_authored_format_range_paragraph(const litryn_authored_format_range *range, size_t index,
                                       const litryn_authored_formatted_text **out_context,
                                       size_t *out_start, size_t *out_end)
{
    if (range == NULL || index >= range->count || out_context == NULL || out_start == NULL ||
        out_end == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_context = &range->paragraphs[index].current;
    *out_start = range->paragraphs[index].start;
    *out_end = range->paragraphs[index].end;
    return LITRYN_OK;
}

litryn_result litryn_edit_range_format_child(const litryn_authored_result *result,
                                             litryn_authored_handle body, size_t index,
                                             litryn_authored_handle *child,
                                             litryn_authored_origin *origin,
                                             litryn_authored_edit_measurement *work)
{
    litryn_result status = litryn_authored_result_child(result, body, index, child);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(result, *child, origin);
    }
    work->authored_records_inspected += 2;
    return status;
}

/* Body order is proved from actual child identity, not visible block ordinals.
 * Binary search never scans unrelated owners. Invisible children are retained. */
static litryn_result format_child_index(const litryn_authored_result *result,
                                        litryn_authored_handle body, size_t count,
                                        litryn_authored_handle wanted, size_t *out,
                                        litryn_authored_edit_measurement *work)
{
    litryn_authored_origin origin;
    litryn_result status = litryn_edit_node_whole(result, wanted, &origin);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        const size_t mid = low + (high - low) / 2;
        litryn_authored_handle child;
        litryn_authored_origin here;
        status = litryn_edit_range_format_child(result, body, mid, &child, &here, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (here.start < origin.start)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    *out = SIZE_MAX;
    if (low < count)
    {
        litryn_authored_handle child;
        status = litryn_edit_range_format_child(result, body, low, &child, &origin, work);
        if (status == LITRYN_OK && litryn_authored_handle_equal(child, wanted))
        {
            *out = low;
        }
    }
    return status;
}

/* The piece of the paragraph a place stands in or at, false for none. */
static litryn_result piece_at(const litryn_authored_profile_projection *projection, size_t at,
                              litryn_authored_profile_piece *out, bool *found,
                              litryn_authored_edit_measurement *work)
{
    *found = false;
    const size_t count = litryn_authored_profile_projection_event_count(projection);
    for (size_t i = 0; i < count && !*found; ++i)
    {
        litryn_authored_profile_event event;
        litryn_result status = litryn_authored_profile_projection_event(projection, i, &event);
        ++work->profile_events_inspected;
        if (status == LITRYN_OK && event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            status = litryn_authored_profile_projection_piece(projection, i, out);
            ++work->authored_records_inspected;
            *found = status == LITRYN_OK && at > out->start && at < out->end;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* The nearest piece a range from `*at` (or, backwards, to it) reaches before any text: then *at
 * moves to the piece's edge, past the headers or closers of the scopes round it. */
static litryn_result reach_piece(const litryn_authored_profile_projection *projection,
                                 const litryn_authored_profile_block *block, bool backwards,
                                 size_t limit, size_t *at, litryn_authored_edit_measurement *work)
{
    for (size_t k = 0; k < block->event_count; ++k)
    {
        const size_t i = block->first_event + (backwards ? block->event_count - 1 - k : k);
        litryn_authored_profile_event event;
        litryn_authored_profile_piece piece;
        litryn_authored_text_fragment fragment;
        litryn_result status = litryn_authored_profile_projection_event(projection, i, &event);
        ++work->profile_events_inspected;
        if (status == LITRYN_OK && event.kind == LITRYN_AUTHORED_PROFILE_PIECE)
        {
            status = litryn_authored_profile_projection_piece(projection, i, &piece);
            ++work->authored_records_inspected;
            if (status == LITRYN_OK && (backwards ? piece.start < *at : piece.end > *at))
            {
                if (backwards ? piece.end <= *at && piece.start >= limit
                              : piece.start >= *at && piece.end <= limit)
                {
                    *at = backwards ? piece.end : piece.start;
                }
                return LITRYN_OK;
            }
        }
        else if (status == LITRYN_OK && event.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
            ++work->text_fragments_inspected;
            const size_t start = fragment.origin.start + event.suppressed_prefix;
            const size_t end =
                fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
            if (status == LITRYN_OK && start < end && (backwards ? start < *at : end > *at))
            {
                return LITRYN_OK;
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* A range starting or ending inside a piece takes it whole, except a \\verb at a place it can be
 * parted (litryn_edit_format_code_parts); at the edge of its text it starts or ends at its edge. */
static litryn_result snap_to_pieces(const litryn_authored_paragraph_text_request *r,
                                    format_paragraph *p, litryn_authored_edit_measurement *work)
{
    for (size_t side = 0; side < 2; ++side)
    {
        size_t *const at = side ? &p->end : &p->start;
        litryn_authored_profile_piece piece;
        bool inside, parts = false;
        litryn_result status = piece_at(p->current.projection, *at, &piece, &inside, work);
        if (status == LITRYN_OK && inside)
        {
            status = litryn_edit_format_code_parts(r, &piece, *at, &parts, work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (inside && !parts)
        {
            const bool none = piece.text_start < piece.text_end &&
                              (side ? *at <= piece.text_start : *at >= piece.text_end);
            *at = (side != 0) != none ? piece.end : piece.start;
        }
    }
    litryn_result status =
        reach_piece(p->current.projection, &p->current.block, false, p->end, &p->start, work);
    return status == LITRYN_OK ? reach_piece(p->current.projection, &p->current.block, true,
                                             p->start, &p->end, work)
                               : status;
}

static litryn_result format_range_create(litryn_allocator allocator,
                                         const litryn_authored_format_range_request *request,
                                         const litryn_authored_content_scope *scope,
                                         litryn_authored_format_range **out_range,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_range == NULL ||
        out_capability == NULL || out_measurement == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_paragraph_text_request *r = &request->first;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if ((r->selection.length == 0 && request->roles[0] == LITRYN_AUTHORED_SELECTION_TEXT &&
         request->roles[1] == LITRYN_AUTHORED_SELECTION_TEXT) ||
        r->selection.start > r->expected_length ||
        r->selection.length > r->expected_length - r->selection.start ||
        r->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        r->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        r->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        r->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 2; ++i)
    {
        if (request->roles[i] < LITRYN_AUTHORED_SELECTION_TEXT ||
            request->roles[i] > LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_handle body;
    litryn_authored_origin origin;
    size_t body_start;
    size_t body_end;
    size_t first;
    size_t last;
    litryn_authored_format_range *range = NULL;
    if (scope)
    {
        if (!scope->records || !scope->bytes || r->expected_length > scope->bytes ||
            r->syntax->records.count > scope->records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (request->roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
            request->roles[1] != LITRYN_AUTHORED_SELECTION_TEXT)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_authored_text_edit_request scoped = {.source = r->source,
                                                          .syntax = r->syntax,
                                                          .result = r->result,
                                                          .source_id = r->source_id,
                                                          .expected_revision = r->expected_revision,
                                                          .expected_length = r->expected_length};
        body = scope->content;
        status = litryn_edit_content_interior(&scoped, *scope, &body_start, &body_end, &work,
                                              &capability);
    }
    else
    {
        status = litryn_edit_deletion_body(r, &body, &origin, &body_start, &body_end, &capability,
                                           &work);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_authored_node_info node;
    status = litryn_authored_result_node(r->result, body, &node);
    if (status == LITRYN_OK)
    {
        status = format_child_index(r->result, body, node.child_count, r->paragraph, &first, &work);
    }
    if (status == LITRYN_OK)
    {
        status = format_child_index(r->result, body, node.child_count, request->last_paragraph,
                                    &last, &work);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (first == SIZE_MAX || last == SIZE_MAX || last < first)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    const size_t count = last - first + 1;
    if (count > (SIZE_MAX - sizeof(*range)) / sizeof(format_paragraph))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    const size_t bytes = sizeof(*range) + count * sizeof(format_paragraph);
    status = litryn_edit_allocate_counted(allocator, bytes, alignof(litryn_authored_format_range),
                                          (void **)&range, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    *range = (litryn_authored_format_range){.allocator = allocator,
                                            .request = *request,
                                            .allocation_size = bytes,
                                            .body = body,
                                            .persistent_right = scope != NULL,
                                            .first_owner = first,
                                            .owner_count = count,
                                            .syntax_publication = r->syntax->publication};
    size_t previous_end = 0;
    for (size_t index = first; index <= last; ++index)
    {
        ++work.formatting_body_owners;
        litryn_authored_handle child;
        status = litryn_edit_range_format_child(r->result, body, index, &child, &origin, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (origin.source_entry != 0 || origin.start < body_start || origin.start > body_end ||
            origin.length > body_end - origin.start)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        if (index != first)
        {
            bool whitespace, newline;
            status = litryn_edit_whitespace_source_range(r->source, r->expected_revision,
                                                         previous_end, origin.start, false,
                                                         &whitespace, &newline, &work);
            if (status != LITRYN_OK || !whitespace)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                goto done;
            }
        }
        if (index == first)
        {
            range->edges[0] = origin;
        }
        if (index == last)
        {
            range->edges[1] = origin;
        }
        previous_end = origin.start + origin.length;
        status = litryn_authored_result_node(r->result, child, &node);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        for (size_t side = 0; side < 2; ++side)
        {
            if (index != (side == 0 ? first : last) ||
                request->roles[side] == LITRYN_AUTHORED_SELECTION_TEXT)
            {
                continue;
            }
            const size_t position = r->selection.start + (side == 0 ? 0 : r->selection.length);
            const bool after = request->roles[side] == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK;
            if (position != origin.start + (after ? origin.length : 0) ||
                (side == 0 ? r->selection.start_affinity : r->selection.end_affinity) !=
                    (after ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                           : LITRYN_AUTHORED_EDIT_BEFORE_NEXT) ||
                (request->roles[side] == LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK &&
                 node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION))
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
        }
        if (node.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            (index != first || request->roles[0] != LITRYN_AUTHORED_SELECTION_TEXT) &&
            (index != last || request->roles[1] != LITRYN_AUTHORED_SELECTION_TEXT))
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, child, &construct);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE || node.child_count != 0 ||
                node.entry_count != 0 || node.flags != 0 || node.issue_count != 0)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                goto done;
            }
            size_t entry;
            status = litryn_edit_leaf_at(r->syntax, origin.start, &entry, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const litryn_syntax_record *record = litryn_syntax_record_at(r->syntax, entry);
            while (record != NULL && (record->type != LITRYN_SYNTAX_RECORD_NODE ||
                                      record->as.node.kind != LITRYN_SYNTAX_CONSTRUCT))
            {
                entry = litryn_syntax_parent_entry(r->syntax, entry);
                record =
                    entry == LITRYN_SYNTAX_NONE ? NULL : litryn_syntax_record_at(r->syntax, entry);
            }
            if (record == NULL || litryn_edit_record_start(r->syntax, entry) != origin.start ||
                record->as.node.length != origin.length)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                goto done;
            }
            const size_t limit = entry + record->as.node.entries;
            for (size_t i = entry; i < limit; ++i)
            {
                record = litryn_syntax_record_at(r->syntax, i);
                ++work.syntax_records_inspected;
                if (record->type == LITRYN_SYNTAX_RECORD_NODE &&
                    (record->as.node.kind == LITRYN_SYNTAX_COMMENT || record->as.node.flags != 0))
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                    goto done;
                }
            }
            if (index == first)
            {
                range->edge_marker[0] = true;
            }
            if (index == last)
            {
                range->edge_marker[1] = true;
            }
            continue;
        }
        if (node.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            goto done;
        }
        format_paragraph *p = &range->paragraphs[range->count];
        *p = (format_paragraph){.owner = child, .body_index = index};
        litryn_authored_paragraph_text_request query = *r;
        query.paragraph = child;
        query.text = !scope           ? litryn_authored_handle_null()
                     : index == first ? r->text
                     : index == last  ? request->last_text
                                      : litryn_authored_handle_null();
        litryn_authored_edit_measurement acquired;
        status = litryn_edit_scoped_formatted_text_query(allocator, &query, scope, &p->current,
                                                         &capability, &acquired);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            ++range->count;
            ++work.formatting_paragraphs;
        }
        status = litryn_edit_include_edit_measurement(&work, acquired);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        p->start =
            index != first                                                ? p->current.visible_start
            : request->roles[0] == LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK ? p->current.visible_start
            : request->roles[0] == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK  ? p->current.visible_end
                                                                          : r->selection.start;
        p->end = index != last ? p->current.visible_end
                 : request->roles[1] == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK
                     ? p->current.visible_end
                 : request->roles[1] == LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK
                     ? p->current.visible_start
                     : r->selection.start + r->selection.length;
        if (p->start < p->current.visible_start || p->end > p->current.visible_end ||
            p->start > p->end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        if (scope && scope->pieces)
        {
            status = snap_to_pieces(r, p, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        litryn_edit_paragraph_context paragraph = {0};
        status = litryn_edit_find_scoped_paragraph_context(r->syntax, r->result, child, scope,
                                                           &paragraph, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        p->syntax_entry = paragraph.syntax_entry;
    }
done:
    if (status == LITRYN_OK && scope &&
        (work.authored_records_inspected > scope->records ||
         work.syntax_records_inspected > scope->records ||
         work.profile_contexts_inspected > scope->records ||
         work.profile_events_inspected > scope->records ||
         work.text_fragments_inspected > scope->records ||
         work.context_bytes_inspected > scope->bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            *out_range = range;
            range = NULL;
        }
        *out_capability = capability;
        *out_measurement = work;
    }
    litryn_authored_format_range_destroy(range);
    return status;
}

/* The last child of `content` starting at or before `start`, as one more than its index; 0 when
 * none does. */
litryn_result litryn_edit_range_child_before(const litryn_authored_result *result,
                                             litryn_authored_handle content, size_t count,
                                             size_t start, size_t *out,
                                             litryn_authored_edit_measurement *work)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        litryn_authored_handle child;
        litryn_authored_origin here;
        litryn_result status =
            litryn_edit_range_format_child(result, content, mid, &child, &here, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (here.start <= start)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    *out = low;
    return LITRYN_OK;
}

/* Whether `core` is a container whose body holds its own text's Paragraphs: a table, a row, a
 * cell, a list, an item, a figure or a caption. */
static bool text_container(litryn_authored_core_form core)
{
    return core == LITRYN_AUTHORED_CORE_TABLE || core == LITRYN_AUTHORED_CORE_ROW ||
           core == LITRYN_AUTHORED_CORE_CELL || core == LITRYN_AUTHORED_CORE_LIST ||
           core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_FIGURE ||
           core == LITRYN_AUTHORED_CORE_CAPTION;
}

/* A table, list or figure written on its own lines after other text is a standalone construct in
 * its Content, not a Paragraph (LANGUAGE §8): the text stands in a Paragraph of its body,
 * through any such construct nested in it (a row or an item on its own lines is one too, so the
 * Paragraph found may be a bare cell's own, in its row's Content). Edits planned there take the
 * outcomes of the same table held in a Paragraph (table_cell_deletion, table_row_lines_deletion).
 * `deep` goes on through a Paragraph whose child holding `start` is such a container (a table first
 * in its text, a cell, an item or a caption), to the innermost Paragraph holding the text: a
 * Paragraph's whole projection reads a container only through a window (authored_profile.c
 * read_profile_shape), so Strong over a cell's text plans in the cell's own Paragraph. `content`
 * and `child` move to that body and Paragraph; `child` is left as it was when no core scope leads
 * to one. */
static litryn_result standalone_paragraph(const litryn_authored_result *result,
                                          litryn_authored_handle *content,
                                          litryn_authored_handle *child, size_t start, bool deep,
                                          litryn_authored_edit_measurement *work)
{
    litryn_authored_handle body = *content, at = *child;
    for (size_t depth = 0; depth < 256; ++depth)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(result, at, &info);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            *content = body;
            *child = at;
            if (!deep)
            {
                return LITRYN_OK;
            }
            size_t low = 0;
            status =
                litryn_edit_range_child_before(result, at, info.child_count, start, &low, work);
            litryn_authored_handle inner;
            litryn_authored_origin here;
            if (status != LITRYN_OK || !low)
            {
                return status;
            }
            status = litryn_edit_range_format_child(result, at, low - 1, &inner, &here, work);
            if (status != LITRYN_OK || here.source_entry || start - here.start >= here.length)
            {
                return status;
            }
            litryn_authored_node_info inner_info;
            litryn_authored_construct_info construct;
            status = litryn_authored_result_node(result, inner, &inner_info);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK || inner_info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
            {
                return status;
            }
            status = litryn_authored_result_construct(result, inner, &construct);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK || !text_container(construct.core_form))
            {
                return status;
            }
            at = inner;
            continue;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            return LITRYN_OK;
        }
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(result, at, &construct);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || !construct.complete ||
            !litryn_authored_core_scope(construct.core_form))
        {
            return status;
        }
        litryn_authored_handle inner = litryn_authored_handle_null();
        for (size_t e = 0; e < info.entry_count && !litryn_authored_handle_is_valid(inner); ++e)
        {
            litryn_authored_entry entry;
            litryn_authored_origin whole;
            status = litryn_authored_result_entry(result, at, e, &entry);
            ++work->authored_records_inspected;
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                status = litryn_edit_node_whole(result, entry.target, &whole);
                ++work->authored_records_inspected;
                if (status == LITRYN_OK && whole.source_entry == 0 && whole.start <= start &&
                    start - whole.start < whole.length)
                {
                    inner = entry.target;
                }
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
        }
        if (!litryn_authored_handle_is_valid(inner))
        {
            return LITRYN_OK;
        }
        litryn_authored_node_info inner_info;
        status = litryn_authored_result_node(result, inner, &inner_info);
        ++work->authored_records_inspected;
        size_t low = 0;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_child_before(result, inner, inner_info.child_count, start,
                                                    &low, work);
        }
        litryn_authored_origin here;
        if (status != LITRYN_OK || !low)
        {
            return status;
        }
        body = inner;
        status = litryn_edit_range_format_child(result, inner, low - 1, &at, &here, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* The cell holding source position `at`: the innermost written cell or bare-cell row containing
 * it, with, for a row, how many of its `|` stand before `at`, or the table's `caption`; none
 * outside every table. */
typedef struct cell_place
{
    litryn_authored_handle owner;
    size_t part;
    bool table;
    bool caption;
} cell_place;

static bool strictly_inside(litryn_authored_origin o, size_t at)
{
    return !o.source_entry && o.start < at && at - o.start < o.length;
}

/* The body of call `node` holding source position `at`, null for none. */
static litryn_result body_holding(const litryn_authored_result *result, litryn_authored_handle node,
                                  const litryn_authored_node_info *info, size_t at,
                                  litryn_authored_handle *body)
{
    *body = litryn_authored_handle_null();
    litryn_result status = LITRYN_OK;
    for (size_t e = 0; status == LITRYN_OK && e < info->entry_count; ++e)
    {
        litryn_authored_entry entry;
        litryn_authored_origin whole;
        status = litryn_authored_result_entry(result, node, e, &entry);
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            status = litryn_edit_node_whole(result, entry.target, &whole);
            if (status == LITRYN_OK && strictly_inside(whole, at))
            {
                *body = entry.target;
            }
        }
    }
    return status;
}

/* The child of `node` holding source position `at`, null for none. */
static litryn_result child_holding(const litryn_authored_result *result,
                                   litryn_authored_handle node, size_t children, size_t at,
                                   litryn_authored_handle *child,
                                   litryn_authored_edit_measurement *work)
{
    *child = litryn_authored_handle_null();
    size_t low = 0;
    litryn_result status = litryn_edit_range_child_before(result, node, children, at, &low, work);
    litryn_authored_handle found;
    litryn_authored_origin whole;
    if (status == LITRYN_OK && low)
    {
        status = litryn_edit_range_format_child(result, node, low - 1, &found, &whole, work);
        if (status == LITRYN_OK && strictly_inside(whole, at))
        {
            *child = found;
        }
    }
    return status;
}

static litryn_result cell_at(const litryn_authored_result *result, litryn_authored_handle content,
                             size_t at, cell_place *out)
{
    *out = (cell_place){litryn_authored_handle_null(), 0, false, false};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node = content, row = litryn_authored_handle_null();
    litryn_authored_core_form outer = LITRYN_AUTHORED_CORE_NONE;
    for (size_t depth = 0; depth < 512; ++depth)
    {
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(result, node, &info);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(result, node, &construct);
            if (status != LITRYN_OK)
            {
                return status;
            }
            litryn_authored_handle body;
            status = body_holding(result, node, &info, at, &body);
            if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body))
            {
                return status;
            }
            const litryn_authored_core_form core = construct.core_form;
            if (core == LITRYN_AUTHORED_CORE_TABLE)
            {
                out->table = true;
            }
            else if (core == LITRYN_AUTHORED_CORE_CELL)
            {
                *out = (cell_place){node, 0, true, false};
            }
            else if (core == LITRYN_AUTHORED_CORE_ROW)
            {
                *out = (cell_place){node, 0, true, false};
                row = body;
            }
            else if (core == LITRYN_AUTHORED_CORE_CAPTION && outer == LITRYN_AUTHORED_CORE_TABLE)
            {
                *out = (cell_place){node, 0, true, true};
            }
            outer = core;
            node = body;
            continue;
        }
        if (info.kind != LITRYN_AUTHORED_CONTENT && info.kind != LITRYN_AUTHORED_PARAGRAPH &&
            info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
            info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE)
        {
            return LITRYN_OK;
        }
        if (litryn_authored_handle_equal(node, row))
        {
            /* A bare cell is the part of its row between `|`s: count those before `at`. */
            for (size_t i = 0; i < info.child_count; ++i)
            {
                litryn_authored_handle child;
                litryn_authored_origin whole;
                litryn_authored_node_info kind;
                status = litryn_edit_range_format_child(result, node, i, &child, &whole, &work);
                if (status == LITRYN_OK)
                {
                    status = litryn_authored_result_node(result, child, &kind);
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (whole.source_entry || whole.start >= at)
                {
                    break;
                }
                out->part += kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
            }
        }
        litryn_authored_handle child;
        status = child_holding(result, node, info.child_count, at, &child, &work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
        {
            return status;
        }
        node = child;
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_range_innermost(const litryn_authored_result *result,
                                          litryn_authored_handle content, size_t at,
                                          litryn_authored_handle *out,
                                          litryn_authored_edit_measurement *work)
{
    litryn_authored_handle node = content;
    while (litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        litryn_authored_handle inner = litryn_authored_handle_null();
        litryn_result status = litryn_authored_result_node(result, node, &info);
        ++work->authored_records_inspected;
        const bool call = info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        if (status == LITRYN_OK)
        {
            *out = call ? *out : node;
            status = call ? body_holding(result, node, &info, at, &inner)
                          : child_holding(result, node, info.child_count, at, &inner, work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        node = inner;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_held_bodies(const litryn_authored_result *result,
                                          litryn_authored_handle content, size_t at,
                                          litryn_vector *out)
{
    if (!result || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node = content;
    while (litryn_authored_handle_is_valid(node))
    {
        litryn_authored_node_info info;
        litryn_authored_handle inner = litryn_authored_handle_null();
        litryn_result status = litryn_authored_result_node(result, node, &info);
        const bool call = info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        if (status == LITRYN_OK)
        {
            status = call ? body_holding(result, node, &info, at, &inner)
                          : child_holding(result, node, info.child_count, at, &inner, &work);
        }
        if (status == LITRYN_OK && call && litryn_authored_handle_is_valid(inner))
        {
            const litryn_authored_held_body held = {node, inner};
            status = litryn_vector_append(out, &held, 1);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        node = inner;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_command_body(const litryn_authored_result *result,
                                           litryn_authored_handle content, size_t at,
                                           litryn_vector *held, litryn_authored_handle *out_call)
{
    if (!out_call)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_call = litryn_authored_handle_null();
    litryn_result status = litryn_authored_held_bodies(result, content, at, held);
    const litryn_authored_held_body *bodies = held->data;
    for (size_t i = held->length; status == LITRYN_OK && i-- > 0;)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(result, bodies[i].call, &construct);
        if (status == LITRYN_OK && construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
            construct.core_form != LITRYN_AUTHORED_CORE_LINK &&
            construct.core_form != LITRYN_AUTHORED_CORE_CODE)
        {
            /* A built-in's body has paragraphs of its own. */
            *out_call = construct.core_form == LITRYN_AUTHORED_CORE_NONE
                            ? bodies[i].call
                            : litryn_authored_handle_null();
            break;
        }
    }
    return status;
}

litryn_result litryn_authored_cell_boundary(const litryn_authored_result *result,
                                            litryn_authored_handle content, size_t start,
                                            size_t end, bool *out_crosses)
{
    if (!result || !out_crosses || end < start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_crosses = false;
    cell_place a, b;
    litryn_result status = cell_at(result, content, start, &a);
    if (status == LITRYN_OK)
    {
        status = cell_at(result, content, end, &b);
    }
    if (status == LITRYN_OK && (a.table || b.table))
    {
        *out_crosses = !litryn_authored_handle_equal(a.owner, b.owner) || a.part != b.part;
    }
    return status;
}

litryn_result litryn_authored_same_cell(const litryn_authored_result *result,
                                        litryn_authored_handle content, size_t start, size_t end,
                                        bool *out_same)
{
    if (!result || !out_same || end < start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_same = false;
    cell_place a, b;
    litryn_result status = cell_at(result, content, start, &a);
    if (status == LITRYN_OK)
    {
        status = cell_at(result, content, end, &b);
    }
    *out_same = status == LITRYN_OK && a.table && b.table && !a.caption &&
                litryn_authored_handle_is_valid(a.owner) &&
                litryn_authored_handle_equal(a.owner, b.owner) && a.part == b.part;
    return status;
}

/* Binary child lookup uses source order only to prune; projection and exact handle
 * membership prove ownership. Generic invocation children remain barriers. */
litryn_result litryn_authored_content_format_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope scope,
    litryn_authored_format_range **out_range, litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_work)
{
    if (!request || !out_range || !out_capability || !out_work || !request->selection.length)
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
    if (!scope.records || !scope.bytes || request->expected_length > scope.bytes ||
        request->syntax->records.count > scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (request->selection.start > request->expected_length ||
        request->selection.length > request->expected_length - request->selection.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!scope.windowed)
    {
        scope.bounded = true;
        scope.window_start = request->selection.start;
        scope.window_end = request->selection.start + request->selection.length;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement acquired = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_format_range *range = NULL;
    size_t body_start;
    size_t body_end;
    status =
        litryn_edit_content_interior(request, scope, &body_start, &body_end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_authored_node_info body;
    status = litryn_authored_result_node(request->result, scope.content, &body);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    litryn_authored_format_range_request r = {
        .first = {.source = request->source,
                  .syntax = request->syntax,
                  .result = request->result,
                  .source_id = request->source_id,
                  .expected_revision = request->expected_revision,
                  .expected_length = request->expected_length,
                  .text = request->target,
                  .selection = request->selection},
        .last_text = last_text,
        .roles = {LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT}};
    /* The Content each end's Paragraph is a child of: the scope's, or a standalone table's. */
    litryn_authored_handle inner[2] = {scope.content, scope.content};
    for (size_t side = 0; side < 2; ++side)
    {
        litryn_authored_handle text = side ? last_text : request->target;
        litryn_authored_origin origin;
        status = litryn_edit_node_whole(request->result, text, &origin);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        size_t low = 0;
        status = litryn_edit_range_child_before(request->result, scope.content, body.child_count,
                                                origin.start, &low, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!low)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            goto done;
        }
        litryn_authored_handle paragraph;
        litryn_authored_origin here;
        status = litryn_edit_range_format_child(request->result, scope.content, low - 1, &paragraph,
                                                &here, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        litryn_authored_paragraph_text_request query = r.first;
        query.paragraph = paragraph;
        query.text = text;
        litryn_authored_formatted_text context = {0};
        litryn_authored_content_scope inner_scope = scope;
        inner_scope.content = inner[side];
        status = litryn_edit_scoped_formatted_text_query(allocator, &query, &inner_scope, &context,
                                                         &capability, &acquired);
        if (status == LITRYN_OK &&
            (capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH ||
             (scope.containers && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)))
        {
            /* No Paragraph: a table, list or figure standing on its own lines is looked into; a
             * Paragraph whose whole projection refused is looked through to its container's. */
            bool deep = capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            for (size_t look = 0; look < 2; ++look)
            {
                status = litryn_edit_include_edit_measurement(&work, acquired);
                acquired = (litryn_authored_edit_measurement){0};
                if (status == LITRYN_OK)
                {
                    status = standalone_paragraph(request->result, &inner[side], &query.paragraph,
                                                  origin.start, deep, &work);
                }
                if (status != LITRYN_OK || litryn_authored_handle_equal(query.paragraph, paragraph))
                {
                    break;
                }
                litryn_authored_profile_projection_destroy(context.projection);
                context = (litryn_authored_formatted_text){0};
                paragraph = query.paragraph;
                inner_scope.content = inner[side];
                capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                status = litryn_edit_scoped_formatted_text_query(allocator, &query, &inner_scope,
                                                                 &context, &capability, &acquired);
                /* A standalone table's body Paragraph holding its rows: on to its cell's. */
                if (status != LITRYN_OK || deep || !scope.containers ||
                    capability != LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
                {
                    break;
                }
                deep = true;
            }
        }
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && side &&
            !litryn_authored_handle_equal(inner[0], inner[1]))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, acquired);
        }
        size_t endpoint = request->selection.start + (side ? request->selection.length : 0);
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
            (endpoint < context.leaf_start || endpoint > context.leaf_end))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
        litryn_authored_profile_projection_destroy(context.projection);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (side)
        {
            r.last_paragraph = paragraph;
        }
        else
        {
            r.first.paragraph = paragraph;
        }
    }
    {
        litryn_authored_content_scope range_scope = scope;
        range_scope.content = inner[0];
        status = format_range_create(allocator, &r, &range_scope, &range, &capability, &acquired);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, acquired);
    }
done:
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.syntax_records_inspected > scope.records ||
                                work.profile_contexts_inspected > scope.records ||
                                work.profile_events_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            *out_range = range;
            range = NULL;
        }
        *out_capability = capability;
        *out_work = work;
    }
    litryn_authored_format_range_destroy(range);
    return status;
}

/* The child of `owner` holding byte `at` (its whole origin), or null. */
litryn_result litryn_edit_range_flow_child(const litryn_authored_result *result,
                                           litryn_authored_handle owner, size_t at,
                                           litryn_authored_handle *out, size_t *index,
                                           litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    ++work->authored_records_inspected;
    size_t low = 0, high = status == LITRYN_OK ? info.child_count : 0;
    litryn_authored_handle child;
    litryn_authored_origin whole;
    while (status == LITRYN_OK && low < high)
    {
        const size_t mid = low + (high - low) / 2;
        status = litryn_edit_range_format_child(result, owner, mid, &child, &whole, work);
        if (status == LITRYN_OK && !whole.source_entry && whole.start <= at)
        {
            low = mid + 1;
        }
        else
        {
            high = mid;
        }
    }
    if (status == LITRYN_OK && low)
    {
        status = litryn_edit_range_format_child(result, owner, low - 1, &child, &whole, work);
        if (status == LITRYN_OK && at - whole.start < whole.length + 1)
        {
            *out = child;
            *index = low - 1;
        }
    }
    return status;
}

/* Whether position `at` of Text `text` is a boundary deletion may cut: a fragment edge, or a
 * scalar boundary inside literal bytes. */
litryn_result litryn_edit_range_flow_cut(const litryn_authored_text_edit_request *r,
                                         litryn_authored_handle text, size_t at, bool *out,
                                         litryn_authored_edit_measurement *work)
{
    *out = false;
    size_t count;
    litryn_result status = litryn_authored_result_text_fragment_count(r->result, text, &count);
    for (size_t i = 0; status == LITRYN_OK && i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        status = litryn_authored_result_text_fragment(r->result, text, i, &fragment);
        ++work->text_fragments_inspected;
        if (status != LITRYN_OK || fragment.origin.source_entry)
        {
            return status;
        }
        const size_t start = fragment.origin.start, end = start + fragment.origin.length;
        if (at == start || at == end)
        {
            *out = true;
            return LITRYN_OK;
        }
        if (at > start && at < end)
        {
            unsigned char byte;
            if (fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
                fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE)
            {
                return LITRYN_OK;
            }
            status = flow_byte(r, at, &byte, work);
            *out = status == LITRYN_OK && (byte & 0xC0) != 0x80;
            return status;
        }
    }
    return status;
}

/* Whether Text `text` is clean and editable here: no literal-group or invalid fragment. */
litryn_result litryn_edit_range_flow_text(const litryn_authored_result *result,
                                          litryn_authored_handle text, bool *out,
                                          litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, text, &info);
    ++work->authored_records_inspected;
    *out = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_TEXT && !info.flags &&
           !info.issue_count;
    size_t count = 0;
    if (*out)
    {
        status = litryn_authored_result_text_fragment_count(result, text, &count);
    }
    for (size_t i = 0; status == LITRYN_OK && *out && i < count; ++i)
    {
        litryn_authored_text_fragment fragment;
        status = litryn_authored_result_text_fragment(result, text, i, &fragment);
        ++work->text_fragments_inspected;
        *out = status == LITRYN_OK && fragment.kind != LITRYN_AUTHORED_TEXT_VERBATIM &&
               fragment.kind != LITRYN_AUTHORED_TEXT_INVALID && !fragment.origin.source_entry;
    }
    return status;
}

/* Replacing a paragraph reference owns only its symbol, not its Content. The
 * caller supplies an exact current Style discovery handle; its enclosing source
 * authority is proved independently here before any inner-body projection. */
/* Whether a command takes its style by name, not as its subject (`\\block(name){…}`). */
static litryn_result style_named_option(const litryn_authored_text_edit_request *r,
                                        litryn_authored_name name, bool *out,
                                        litryn_authored_edit_measurement *work)
{
    /* Room for every built-in command's name: their lengths summed, from the one table. */
#define NAME_ROOM(name, subject) +sizeof(name)
    unsigned char bytes[1 LITRYN_BUILT_IN_COMMANDS(NAME_ROOM)];
#undef NAME_ROOM
    litryn_authored_origin spelled;
    litryn_result status = litryn_authored_result_name_segment(r->result, name, 0, &spelled);
    ++work->authored_records_inspected;
    *out = false;
    if (status != LITRYN_OK || spelled.length > sizeof(bytes))
    {
        return status;
    }
    status =
        litryn_authored_result_copy_origin(r->result, &spelled, r->source_id, r->source, bytes);
    work->context_bytes_inspected += spelled.length;
    const char *subject =
        status == LITRYN_OK ? litryn_command_subject(bytes, spelled.length) : NULL;
    *out = !subject || strcmp(subject, "style") != 0;
    return status;
}

/* The range of the one paragraph of `body`, whose text stands in it itself: `owner`, a call of kind
 * `core` whose body it is, or a Content written as one literal group. `whole` gives the paragraph's
 * bytes where they are not the body's own. The caller destroys *out, given with a refusal too. */
static litryn_result
body_range_create(litryn_allocator allocator, const litryn_authored_text_edit_request *request,
                  litryn_authored_handle last_text, const litryn_authored_content_scope *outer,
                  litryn_authored_handle owner, litryn_authored_core_form core,
                  litryn_authored_handle body, const litryn_authored_origin *whole,
                  litryn_authored_format_range **out, litryn_authored_edit_measurement *work,
                  litryn_authored_edit_capability *capability)
{
    const size_t bytes = sizeof(litryn_authored_format_range) + sizeof(format_paragraph);
    litryn_result status = litryn_edit_allocate_counted(
        allocator, bytes, alignof(litryn_authored_format_range), (void **)out, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_format_range *const range = *out;
    *range = (litryn_authored_format_range){
        .allocator = allocator,
        .allocation_size = bytes,
        .count = 1,
        .owner_count = 1,
        .body = body,
        .syntax_publication = request->syntax->publication,
        .request = {.first = {.source = request->source,
                              .syntax = request->syntax,
                              .result = request->result,
                              .source_id = request->source_id,
                              .expected_revision = request->expected_revision,
                              .expected_length = request->expected_length,
                              .text = request->target,
                              .selection = request->selection},
                    .last_text = last_text,
                    .roles = {LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT}}};
    format_paragraph *p = &range->paragraphs[0];
    *p = (format_paragraph){.owner = owner,
                            .start = request->selection.start,
                            .end = request->selection.start + request->selection.length};
    if (core == LITRYN_AUTHORED_CORE_LISTING)
    {
        /* A \\verbatim's text is literal and nothing is written in it: its own options alone
         * change, for all of it. */
        litryn_authored_origin text;
        status = litryn_edit_node_whole(request->result, body, &text);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK &&
            (text.source_entry || p->start < text.start || p->end > text.start + text.length))
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
        p->current.paragraph = *whole;
        p->current.visible_start = p->current.leaf_start = p->start;
        p->current.visible_end = p->current.leaf_end = p->end;
        return status;
    }
    litryn_authored_profile_context root;
    /* A windowed caller's window and realized objects hold in the scope's body too. A list
     * item's or a table cell's body is block text, its paragraph a Paragraph of its own: the one
     * paragraph it holds is projected as a window at the selection reads it (a second refuses). */
    bool held = false;
    if (core == LITRYN_AUTHORED_CORE_ITEM || core == LITRYN_AUTHORED_CORE_CELL)
    {
        litryn_authored_node_info node;
        status = litryn_authored_result_node(request->result, body, &node);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t i = 0; i < node.child_count; ++i)
        {
            litryn_authored_handle child;
            litryn_authored_node_info child_node;
            status = litryn_authored_result_child(request->result, body, i, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(request->result, child, &child_node);
            }
            work->authored_records_inspected += 2;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (child_node.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
                (child_node.kind == LITRYN_AUTHORED_PARAGRAPH && held))
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
                return status;
            }
            held = held || child_node.kind == LITRYN_AUTHORED_PARAGRAPH;
        }
    }
    const litryn_authored_content_scope inner = {
        .content = body,
        .records = outer->records,
        .bytes = outer->bytes,
        .windowed = outer->windowed || held,
        .pieces = outer->pieces,
        .window_start = outer->windowed ? outer->window_start : request->selection.start,
        .window_end = outer->windowed ? outer->window_end : request->selection.start,
        .realized = outer->realized};
    status = litryn_edit_project_edit_content(
        &inner, allocator, request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length, body, litryn_authored_handle_null(),
        &p->current.projection, &p->current.block, &root, work, capability);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    p->current.paragraph = whole ? *whole : root.whole_origin;
    /* Even a suppressed/empty second paragraph is a sibling, not permission
     * to restyle the whole Content on behalf of its one visible paragraph. */
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(p->current.projection);
         ++i)
    {
        litryn_authored_profile_event event;
        status = litryn_authored_profile_projection_event(p->current.projection, i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
            return status;
        }
    }
    for (size_t side = 0; side < 2; ++side)
    {
        status = litryn_edit_formatted_projection_text(
            request->result, &p->current, side ? last_text : request->target, capability, work);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        const size_t position = side ? p->end : p->start;
        if (position < p->current.leaf_start || position > p->current.leaf_end)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            return status;
        }
    }
    return status;
}

/* Whether the text of a Content stands in it itself, no Paragraph between: a body written as one
 * literal group (FRONTEND "Literal groups"). */
static litryn_result text_itself(const litryn_authored_result *result,
                                 litryn_authored_handle content, bool *out)
{
    litryn_authored_node_info info;
    litryn_authored_handle child;
    *out = false;
    litryn_result status = litryn_authored_result_node(result, content, &info);
    if (status != LITRYN_OK || info.child_count != 1)
    {
        return status;
    }
    status = litryn_authored_result_child(result, content, 0, &child);
    status = status == LITRYN_OK ? litryn_authored_result_node(result, child, &info) : status;
    *out = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_TEXT;
    return status;
}

/* A paragraph's own scope, for a paragraph style or another change of its options: the element or
 * \\block round this one paragraph. */
static litryn_result paragraph_scope_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope outer,
    litryn_authored_handle style, litryn_authored_format_range **out_range,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!request)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool scoped = litryn_authored_handle_is_valid(style);
    if (!scoped)
    {
        bool itself;
        const litryn_result status = text_itself(request->result, outer.content, &itself);
        if (status != LITRYN_OK || !itself)
        {
            return status != LITRYN_OK
                       ? status
                       : litryn_authored_content_format_range_create(allocator, request, last_text,
                                                                     outer, out_range,
                                                                     out_capability, out_work);
        }
    }
    if (!litryn_allocator_is_valid(allocator) || !out_range || !out_capability || !out_work ||
        !outer.records || !outer.bytes || !request->selection.length ||
        request->selection.start > request->expected_length ||
        request->selection.length > request->expected_length - request->selection.start)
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
    if (request->expected_length > outer.bytes || request->syntax->records.count > outer.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_format_range *range = NULL;
    litryn_authored_origin value = {0};
    size_t subject_end = 0;    /* Where a heading's id ends in its options. */
    bool style_option = false; /* Its style is its `style:` option, not a \\block's subject. */
    bool row = false;          /* A bare cell's row (below). */
    size_t start;
    size_t end;
    status = litryn_edit_content_interior(request, outer, &start, &end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_authored_node_info node;
    litryn_authored_construct_info construct;
    litryn_authored_origin whole = {.start = start, .length = end - start};
    if (!scoped)
    {
        status = body_range_create(allocator, request, last_text, &outer, outer.content,
                                   LITRYN_AUTHORED_CORE_NONE, outer.content, &whole, &range, &work,
                                   &capability);
        goto done;
    }
    status = litryn_authored_result_node(request->result, style, &node);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    ++work.authored_records_inspected;
    if (node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || node.flags || node.issue_count ||
        node.child_count || node.reference_count)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
        goto done;
    }
    status = litryn_authored_result_construct(request->result, style, &construct);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(request->result, style, &whole);
    }
    work.authored_records_inspected += 2;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    const bool element = construct.core_form == LITRYN_AUTHORED_CORE_HEADING;
    style_option = construct.core_form == LITRYN_AUTHORED_CORE_ITEM ||
                   construct.core_form == LITRYN_AUTHORED_CORE_CAPTION ||
                   construct.core_form == LITRYN_AUTHORED_CORE_CELL || element ||
                   construct.core_form == LITRYN_AUTHORED_CORE_LISTING;
    if (construct.core_form == LITRYN_AUTHORED_CORE_BLOCK && construct.has_name)
    {
        /* A \\quote, \\title or \\author is a block too, its style an option as an element's. */
        status = style_named_option(request, construct.name, &style_option, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    /* A row: the paragraph is a bare cell's, the row's text between `|`s (LANGUAGE §8), whose
     * own scope is new, the \\cell the caller writes round it; the row's options are not its. */
    row = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
    if (!construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_BLOCK && !style_option && !row) ||
        whole.source_entry || whole.start < start || whole.start > end ||
        whole.length > end - whole.start || !whole.length)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    size_t entry;
    status = litryn_edit_leaf_at(request->syntax, whole.start, &entry, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    while (entry != LITRYN_SYNTAX_NONE)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
        if (++work.syntax_records_inspected > outer.records)
        {
            status = LITRYN_ERROR_LIMIT;
            goto done;
        }
        if (record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == LITRYN_SYNTAX_CONSTRUCT &&
            litryn_edit_record_start(request->syntax, entry) == whole.start &&
            record->as.node.length == whole.length)
        {
            break;
        }
        entry = litryn_syntax_parent_entry(request->syntax, entry);
    }
    if (entry == LITRYN_SYNTAX_NONE ||
        !litryn_edit_syntax_node_clean(request->syntax, entry, &work))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    litryn_authored_handle body = litryn_authored_handle_null();
    for (size_t i = 0; i < node.entry_count; ++i)
    {
        litryn_authored_entry argument;
        status = litryn_authored_result_entry(request->result, style, i, &argument);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (++work.authored_records_inspected > outer.records)
        {
            status = LITRYN_ERROR_LIMIT;
            goto done;
        }
        if (argument.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            if (litryn_authored_handle_is_valid(body))
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                goto done;
            }
            body = argument.target;
            continue;
        }
        if (row)
        {
            continue;
        }
        litryn_authored_node_info binding;
        status = litryn_authored_result_node(request->result, argument.target, &binding);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        /* A block's style is its subject: the positional first argument. */
        const bool subject = binding.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT;
        if (argument.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            (binding.kind != LITRYN_AUTHORED_BINDING && !subject) || binding.flags ||
            binding.issue_count || binding.entry_count != 1)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            goto done;
        }
        if (subject && construct.core_form != LITRYN_AUTHORED_CORE_BLOCK)
        {
            litryn_authored_origin id;
            status = litryn_edit_node_whole(request->result, argument.target, &id);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            subject_end = id.start + id.length;
            continue;
        }
        if (!subject)
        {
            litryn_authored_name key;
            size_t segments;
            litryn_authored_origin origin;
            status = litryn_authored_result_name(request->result, argument.target, &key);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_name_segment_count(request->result, key, &segments);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_name_segment(request->result, key, 0, &origin);
            }
            work.authored_records_inspected += 3;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (segments != 1 || origin.length > 24)
            {
                continue;
            }
            unsigned char spelling[24];
            status = litryn_authored_result_copy_origin(
                request->result, &origin, request->source_id, request->source, spelling);
            work.context_bytes_inspected += origin.length;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (!style_option || origin.length != 5 || memcmp(spelling, "style", 5))
            {
                continue;
            }
        }
        litryn_authored_entry supplied;
        status = litryn_authored_result_entry(request->result, argument.target, 0, &supplied);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(request->result, supplied.target, &binding);
        }
        work.authored_records_inspected += 2;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (value.length || supplied.kind != LITRYN_AUTHORED_ENTRY_VALUE ||
            binding.kind != LITRYN_AUTHORED_SYMBOL || binding.flags || binding.issue_count)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
            goto done;
        }
        status = litryn_edit_node_whole(request->result, supplied.target, &value);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (!litryn_authored_handle_is_valid(body) || value.source_entry ||
        (value.length && value.start < whole.start) || value.start > whole.start + whole.length ||
        (value.length && value.length > whole.start + whole.length - value.start))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
        goto done;
    }
    status = litryn_authored_result_node(request->result, body, &node);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (node.kind != LITRYN_AUTHORED_CONTENT || !node.child_count || node.flags || node.issue_count)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    if (row)
    {
        /* The bare cell's own Paragraph in the row's body, as a paragraph without a scope is
         * found in its text's (a windowed caller's window too): its new scope goes round that
         * Paragraph alone. */
        const litryn_authored_content_scope cell = {.content = body,
                                                    .records = outer.records,
                                                    .bytes = outer.bytes,
                                                    .windowed = outer.windowed,
                                                    .pieces = outer.pieces,
                                                    .window_start = outer.window_start,
                                                    .window_end = outer.window_end,
                                                    .realized = outer.realized};
        litryn_authored_edit_measurement acquired = {0};
        status = litryn_authored_content_format_range_create(allocator, request, last_text, cell,
                                                             &range, &capability, &acquired);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, acquired);
        }
        goto done;
    }
    status =
        body_range_create(allocator, request, last_text, &outer, style, construct.core_form, body,
                          construct.core_form == LITRYN_AUTHORED_CORE_LISTING ? &whole : NULL,
                          &range, &work, &capability);

done:
    if (status == LITRYN_OK && (work.authored_records_inspected > outer.records ||
                                work.syntax_records_inspected > outer.records ||
                                work.context_bytes_inspected > outer.bytes ||
                                work.profile_contexts_inspected > outer.records ||
                                work.profile_events_inspected > outer.records))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK)
    {
        if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            range->paragraph_scope = scoped && !row;
            range->scope_owner = style;
            range->paragraph_style = value;
            range->subject_end = subject_end;
            range->style_option = style_option;
            range->bare_cell = row;
            *out_range = range;
            range = NULL;
        }
        *out_capability = capability;
        *out_work = work;
    }
    litryn_authored_format_range_destroy(range);
    return status;
}

/* A paragraph is selected by its Texts: the pieces before its first and after its last (a field, a
 * formula) are in it too. */
static litryn_result take_edge_pieces(format_paragraph *p, litryn_authored_edit_measurement *work)
{
    const size_t start = p->start;
    const size_t end = p->end;
    size_t before = p->current.visible_start;
    size_t after = p->current.visible_end;
    for (size_t k = 0; k < p->current.block.event_count; ++k)
    {
        const size_t i = p->current.block.first_event + k;
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        litryn_result status =
            litryn_authored_profile_projection_event(p->current.projection, i, &event);
        ++work->profile_events_inspected;
        if (status == LITRYN_OK && event.kind == LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            status =
                litryn_authored_profile_projection_fragment(p->current.projection, i, &fragment);
            ++work->text_fragments_inspected;
            const size_t a = fragment.origin.start + event.suppressed_prefix;
            const size_t b =
                fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
            before = status == LITRYN_OK && a < b && a < start ? start : before;
            after = status == LITRYN_OK && a < b && b > end ? end : after;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    p->start = before;
    p->end = after;
    return LITRYN_OK;
}

litryn_result litryn_authored_paragraph_style_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope outer,
    litryn_authored_handle style, litryn_authored_format_range **out_range,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    litryn_authored_format_range *range = NULL;
    litryn_result status = paragraph_scope_range_create(allocator, request, last_text, outer, style,
                                                        &range, out_capability, out_work);
    for (size_t i = 0; status == LITRYN_OK && range && i < range->count; ++i)
    {
        status = take_edge_pieces(&range->paragraphs[i], out_work);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_format_range_destroy(range);
        return status;
    }
    if (range)
    {
        *out_range = range;
    }
    return LITRYN_OK;
}

/* Operation-local scoped acquisition; the same selected-break planner owns all
 * wrapper, atom, Unicode and source-hazard policy. Only empty-right persistence differs. */
litryn_result litryn_edit_scoped_range_break_plan(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    const litryn_authored_content_scope *scope, litryn_authored_edit_line_ending ending,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !scope || !out_plan ||
        !out_disposition || !out_capability || !out_work)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_format_range_request r = {
        .first = *request,
        .last_paragraph = request->paragraph,
        .last_text = request->text,
        .roles = {LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT}};
    litryn_authored_format_range *range = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement planned = {0};
    litryn_result status = format_range_create(allocator, &r, scope, &range, &capability, &work);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_authored_range_paragraph_break_plan(allocator, range, ending, &plan,
                                                            &disposition, &capability, &planned);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, planned);
        }
    }
    litryn_authored_format_range_destroy(range);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    *out_work = work;
    return LITRYN_OK;
}

/* Where a selection endpoint lands after the edits: an edit at the endpoint counts before it when
 * `start` (its insertion joins the selection's start, or a shield joins its end). Such an edit's
 * deleted bytes lie after the endpoint: removing a wrapper's closer after a selected `\space`
 * and writing its `()` there leaves the endpoint after the `()`. */
litryn_result litryn_edit_range_format_map_endpoint(const litryn_authored_plan_edit *edits,
                                                    size_t count, size_t position, bool start,
                                                    size_t *out)
{
    size_t mapped = position;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        if (edit.start > position || (!start && edit.start == position))
        {
            break;
        }
        if (edit.start == position)
        {
            if (!litryn_edit_add_size(mapped, edit.insert_length, &mapped))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
            continue;
        }
        if (edit.delete_length > position - edit.start || edit.delete_length > mapped)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        mapped -= edit.delete_length;
        if (!litryn_edit_add_size(mapped, edit.insert_length, &mapped))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
    }
    *out = mapped;
    return LITRYN_OK;
}

/* Scalar/atom validation is source-planner policy. The action independently
 * validates graphemes over this same whole Paragraph, including its suffix. */
litryn_result litryn_edit_range_format_fragment_valid(
    const litryn_authored_paragraph_text_request *request, litryn_authored_text_fragment fragment,
    size_t start, size_t end, bool *out_valid, litryn_authored_edit_measurement *work)
{
    *out_valid = false;
    if (fragment.kind != LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
    {
        *out_valid =
            !(start > fragment.origin.start &&
              start < fragment.origin.start + fragment.origin.length) &&
            !(end > fragment.origin.start && end < fragment.origin.start + fragment.origin.length);
        return LITRYN_OK;
    }
    litryn_source_cursor cursor;
    litryn_result status =
        litryn_source_cursor_seek(request->source, fragment.origin.start, &cursor);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t limit = fragment.origin.start + fragment.origin.length;
    litryn_utf8_decoder decoder = {.valid = true};
    bool boundaries = true;
    while (cursor.position < limit)
    {
        const unsigned char *bytes;
        size_t length;
        if (!litryn_source_cursor_span(&cursor, &bytes, &length))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (length > limit - cursor.position)
        {
            length = limit - cursor.position;
        }
        work->context_bytes_inspected += length;
        for (size_t i = 0; i < length; ++i)
        {
            const bool scalar = litryn_utf8_decode_byte(&decoder, bytes[i]);
            const size_t position = cursor.position + i + 1;
            if ((position == start || position == end) && !scalar)
            {
                boundaries = false;
            }
        }
        litryn_source_cursor_advance(&cursor, length);
    }
    *out_valid = decoder.valid && decoder.have == 0 && boundaries;
    return LITRYN_OK;
}

/* One optional library qualifier: `house.body` names a style a \\use brought in. */
static bool style_name_valid(const unsigned char *name, size_t length)
{
    const unsigned char *dot = length ? memchr(name, '.', length) : NULL;
    if (dot)
    {
        const size_t first = (size_t)(dot - name);
        return litryn_name_valid(name, first, false) &&
               litryn_name_valid(dot + 1, length - first - 1, false);
    }
    return litryn_name_valid(name, length, false) &&
           !(length == 4 && (!memcmp(name, "none", 4) || !memcmp(name, "true", 4))) &&
           !(length == 5 && !memcmp(name, "false", 5));
}

/* Whether child `index` of `body` is a paragraph separator, and its extent. */
static litryn_result separator_at(const litryn_authored_result *result, litryn_authored_handle body,
                                  size_t index, litryn_authored_origin *whole, bool *out,
                                  litryn_authored_edit_measurement *work)
{
    litryn_authored_handle child;
    litryn_authored_node_info info = {0};
    litryn_result status = litryn_edit_range_format_child(result, body, index, &child, whole, work);
    status = status == LITRYN_OK ? litryn_authored_result_node(result, child, &info) : status;
    ++work->authored_records_inspected;
    *out = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    return status;
}

/* Whether Content `body` holds a paragraph separator among its children. */
static litryn_result body_separated(const litryn_authored_result *result,
                                    litryn_authored_handle body, bool *out,
                                    litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, body, &info);
    ++work->authored_records_inspected;
    for (size_t k = 0; status == LITRYN_OK && !*out && k < info.child_count; ++k)
    {
        litryn_authored_origin whole;
        status = separator_at(result, body, k, &whole, out, work);
    }
    return status;
}

/* The source extent of the paragraph [from, to) when it is one of several in a \block or \format
 * body (its paragraphs are transparent flow in the root Paragraph holding it): in the innermost
 * such body holding the whole range, from the separator before it (or the body's opening brace)
 * to the separator after it (or the closing brace). `*out_body` is null where no body holding
 * the range has a separator: the root Paragraph is the paragraph. A separator inside the range
 * is not one paragraph: `*out_capability` refuses. */
static litryn_result body_paragraph_extent(const litryn_authored_paragraph_text_request *r,
                                           litryn_authored_handle paragraph, size_t from, size_t to,
                                           litryn_authored_handle *out_body, size_t *out_start,
                                           size_t *out_end,
                                           litryn_authored_edit_capability *out_capability,
                                           litryn_authored_edit_measurement *work)
{
    *out_body = litryn_authored_handle_null();
    litryn_authored_handle owner = paragraph;
    litryn_authored_handle found = litryn_authored_handle_null();
    litryn_result status = LITRYN_OK;
    for (size_t depth = 0; depth < 64; ++depth)
    {
        litryn_authored_handle ci, cj;
        size_t i = 0, j = 0;
        status = litryn_edit_range_flow_child(r->result, owner, from, &ci, &i, work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_flow_child(r->result, owner, to - 1, &cj, &j, work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(ci) ||
            !litryn_authored_handle_equal(ci, cj))
        {
            break;
        }
        litryn_authored_node_info info;
        litryn_authored_construct_info construct;
        status = litryn_authored_result_node(r->result, ci, &info);
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            status = litryn_authored_result_construct(r->result, ci, &construct);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
            !construct.complete ||
            (construct.core_form != LITRYN_AUTHORED_CORE_BLOCK &&
             construct.core_form != LITRYN_AUTHORED_CORE_STYLE))
        {
            break;
        }
        litryn_authored_handle body = litryn_authored_handle_null();
        for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(r->result, ci, e, &entry);
            ++work->authored_records_inspected;
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                body = entry.target;
            }
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body))
        {
            break;
        }
        bool separated = false;
        status = body_separated(r->result, body, &separated, work);
        if (status != LITRYN_OK)
        {
            break;
        }
        if (separated)
        {
            found = body;
        }
        owner = body;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(found))
    {
        return status;
    }
    litryn_authored_handle ci, cj;
    size_t i = 0, j = 0;
    status = litryn_edit_range_flow_child(r->result, found, from, &ci, &i, work);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_flow_child(r->result, found, to - 1, &cj, &j, work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!litryn_authored_handle_is_valid(ci) || !litryn_authored_handle_is_valid(cj) || j < i)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_content_scope scope = {
        .content = found, .records = SIZE_MAX, .bytes = SIZE_MAX};
    const litryn_authored_text_edit_request interior = {.source = r->source,
                                                        .syntax = r->syntax,
                                                        .result = r->result,
                                                        .source_id = r->source_id,
                                                        .expected_revision = r->expected_revision,
                                                        .expected_length = r->expected_length};
    size_t start, end;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_content_interior(&interior, scope, &start, &end, work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *out_capability = capability;
        return status;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(r->result, found, &info);
    ++work->authored_records_inspected;
    /* Out from the children the range stands in to the separator beside them on each side: those
     * farther part other paragraphs. */
    bool parted[2] = {false, false};
    for (size_t k = i; status == LITRYN_OK && !parted[1] && k < info.child_count; ++k)
    {
        litryn_authored_origin whole;
        status = separator_at(r->result, found, k, &whole, &parted[1], work);
        end = status == LITRYN_OK && parted[1] ? whole.start : end;
        if (status == LITRYN_OK && parted[1] && (whole.source_entry || k <= j))
        {
            *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            return LITRYN_OK;
        }
    }
    for (size_t k = i; status == LITRYN_OK && !parted[0] && k-- > 0;)
    {
        litryn_authored_origin whole;
        status = separator_at(r->result, found, k, &whole, &parted[0], work);
        start = status == LITRYN_OK && parted[0] ? whole.start + whole.length : start;
    }
    if (status == LITRYN_OK && start < end && start <= from && to <= end)
    {
        *out_body = found;
        *out_start = start;
        *out_end = end;
    }
    else if (status == LITRYN_OK)
    {
        *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    }
    return status;
}

/* Whether the byte at `at` is a space or a line ending that shows nothing at a paragraph's edge:
 * the text's own, in a literal group too, not a call's. */
static litryn_result edge_blank(const litryn_authored_paragraph_text_request *r, size_t at,
                                bool *out, litryn_authored_edit_measurement *work)
{
    unsigned char byte;
    *out = false;
    litryn_result status = litryn_source_copy(r->source, r->expected_revision, at, 1, &byte);
    ++work->context_bytes_inspected;
    if (status != LITRYN_OK || (byte != '\n' && byte != '\r' && byte != ' ' && byte != '\t'))
    {
        return status;
    }
    size_t leaf;
    status = litryn_edit_leaf_at(r->syntax, at, &leaf, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(r->syntax, leaf);
    *out = record && record->type == LITRYN_SYNTAX_RECORD_NODE &&
           (record->as.node.kind == LITRYN_SYNTAX_TRIVIA ||
            record->as.node.kind == LITRYN_SYNTAX_SPACE ||
            record->as.node.kind == LITRYN_SYNTAX_SOFT_NEWLINE ||
            record->as.node.kind == LITRYN_SYNTAX_RAW_CONTENT ||
            record->as.node.kind == LITRYN_SYNTAX_LITERAL_PAYLOAD);
    return LITRYN_OK;
}

/* Where a paragraph's new scope closes: before the spaces and line endings that end its last
 * line, so the line break or blank line between it and what follows stays outside the scope and
 * keeps separating them (a `\\heading`, `\\endnotes` or text after it keeps its own paragraph).
 * A comment ends with its line, excluding the line ending (FRONTEND "Comments and Lua"): after a
 * final comment the closer goes on a new line of its own, before those line endings. The bytes
 * kept outside stay exact. */
static litryn_result paragraph_closer(const litryn_authored_paragraph_text_request *r, size_t start,
                                      size_t end, size_t *out_at, bool *out_comment,
                                      litryn_authored_edit_measurement *work)
{
    size_t at = end;
    for (bool blank = true; at > start;)
    {
        const litryn_result status = edge_blank(r, at - 1, &blank, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!blank)
        {
            break;
        }
        --at;
    }
    if (at == start)
    {
        at = end; /* Nothing but spaces: as written. */
    }
    size_t leaf;
    const litryn_result status = litryn_edit_leaf_at(r->syntax, at - 1, &leaf, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_syntax_record *last = litryn_syntax_record_at(r->syntax, leaf);
    *out_comment = last && last->type == LITRYN_SYNTAX_RECORD_NODE &&
                   last->as.node.kind == LITRYN_SYNTAX_COMMENT;
    *out_at = at;
    return LITRYN_OK;
}

/* Where a new scope of a range's one paragraph opens and closes. It opens at its text: the
 * indentation before it and the objects anchored free there, which take no room, stay where they
 * stand. Among others in a \\block or \\format body (one round several paragraphs) the paragraph is
 * the extent between its separators there: the scope goes inside that body, round this paragraph
 * alone, and its siblings keep theirs. */
static litryn_result paragraph_place(const litryn_authored_format_range *range, size_t *out_start,
                                     size_t *out_end, bool *out_comment,
                                     litryn_authored_edit_capability *capability,
                                     litryn_authored_edit_measurement *work)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    const format_paragraph *p = &range->paragraphs[0];
    const size_t text = r->selection.start;
    litryn_authored_handle body;
    size_t start = p->current.paragraph.start;
    size_t end = start + p->current.paragraph.length;
    *capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status =
        body_paragraph_extent(r, p->owner, p->start, p->end, &body, &start, &end, capability, work);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    const litryn_authored_text_edit_request request = {.source = r->source,
                                                       .syntax = r->syntax,
                                                       .result = r->result,
                                                       .source_id = r->source_id,
                                                       .expected_revision = r->expected_revision,
                                                       .expected_length = r->expected_length};
    if (start < text)
    {
        status = litryn_authored_free_run(
            &request, litryn_authored_handle_is_valid(body) ? body : p->owner, text, &start, work);
    }
    for (bool blank = true; status == LITRYN_OK && blank && start < text;)
    {
        status = edge_blank(r, start, &blank, work);
        start += status == LITRYN_OK && blank;
    }
    *out_start = start;
    return status == LITRYN_OK ? paragraph_closer(r, start, end, out_end, out_comment, work)
                               : status;
}

/* A paragraph style's name `name` with its `option`'s (`style`, NULL for a block's subject) as the
 * first option of `list`, in the form of what is written there (EDITING "Written source"). */
static litryn_result style_first(const litryn_authored_paragraph_text_request *r,
                                 litryn_authored_origin list, const char *option,
                                 const unsigned char *name, size_t length, litryn_spelling *out,
                                 size_t *at)
{
    const bool compact = litryn_form_compact(r->source, r->expected_revision, list, false);
    const litryn_form_place place =
        litryn_form_option(r->source, r->expected_revision, list, list.start + 1, compact);
    *at = place.start;
    litryn_result status = litryn_spelling_add(out, place.before);
    status = status == LITRYN_OK && option ? litryn_spelling_add(out, option) : status;
    status = status == LITRYN_OK && option ? litryn_spelling_add(out, litryn_form_colon(compact))
                                           : status;
    status = status == LITRYN_OK ? litryn_spelling_append(out, name, length) : status;
    return status == LITRYN_OK ? litryn_spelling_add(out, place.after) : status;
}

/* An element's new paragraph style: its own `style:` option (LANGUAGE §6), written first in its
 * options, spaced as they are (`\\item(style: lead, align: end)`), after a heading's id
 * (`\\heading(place, style: lead)`), or as its one option after its name
 * (`\\caption(style: lead)`). An existing one is replaced in place by the caller. */
static litryn_result style_option_plan(litryn_allocator allocator,
                                       const litryn_authored_format_range *range,
                                       const unsigned char *name, size_t length,
                                       litryn_authored_edit_measurement work,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    litryn_authored_node_info scope;
    litryn_result status = litryn_authored_result_node(r->result, range->scope_owner, &scope);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_origin arguments = {0}, call = {0};
    for (size_t i = 0; i < scope.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(r->result, range->scope_owner, i, &origin);
        if (status != LITRYN_OK)
        {
            return status;
        }
        ++work.authored_records_inspected;
        if (origin.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
        {
            arguments = origin;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_NAME)
        {
            call = origin;
        }
    }
    /* `style: ` and `, ` round the name. */
    if (arguments.source_entry || call.source_entry || (!arguments.length && !call.length) ||
        !length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling opening;
    litryn_spelling_init(&opening, allocator);
    size_t at = range->subject_end;
    if (arguments.length && at)
    {
        status = litryn_spelling_add(
            &opening, litryn_form_compact(r->source, r->expected_revision, arguments, false)
                          ? ",style:"
                          : ", style: ");
        status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
    }
    else
    {
        arguments.start = arguments.length ? arguments.start : call.start + call.length;
        status = style_first(r, arguments, "style", name, length, &opening, &at);
    }
    if (status == LITRYN_OK)
    {
        const litryn_authored_plan_edit edit = {at, 0, (const unsigned char *)opening.bytes,
                                                opening.length};
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            &edit, 1, edit.start, edit.start, r->selection.start + edit.insert_length,
            r->selection.length, r->selection.start_affinity, r->selection.end_affinity,
            LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
            out_disposition, out_capability, out_measurement);
    }
    litryn_spelling_destroy(&opening);
    return status;
}

litryn_result litryn_authored_paragraph_style_range_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    const unsigned char *name, size_t length, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !range || !out_plan || !out_disposition ||
        !out_capability || !style_name_valid(name, length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (r->syntax->publication != range->syntax_publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    if (range->count != 1 || range->owner_count != 1 ||
        range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const format_paragraph *p = &range->paragraphs[0];
    if (p->start != p->current.visible_start || p->end != p->current.visible_end ||
        p->start == p->end)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    if (range->paragraph_style.length)
    {
        const litryn_authored_origin original = range->paragraph_style;
        /* The name written there, however long, against the one asked for. */
        bool equal = original.length == length;
        if (equal)
        {
            litryn_spelling previous;
            litryn_spelling_init(&previous, allocator);
            char *bytes = NULL;
            status = litryn_spelling_extend(&previous, original.length, &bytes);
            status = status == LITRYN_OK
                         ? litryn_source_copy(r->source, r->expected_revision, original.start,
                                              original.length, bytes)
                         : status;
            equal = status == LITRYN_OK && !memcmp(bytes, name, length);
            litryn_spelling_destroy(&previous);
            if (status != LITRYN_OK)
            {
                return status;
            }
            work.context_bytes_inspected += original.length;
        }
        const litryn_authored_plan_edit edit = {.start = original.start,
                                                .delete_length = original.length,
                                                .insert = name,
                                                .insert_length = length};
        size_t post;
        status = litryn_edit_range_format_map_endpoint(&edit, equal ? 0 : 1, r->selection.start,
                                                       false, &post);
        if (status != LITRYN_OK)
        {
            return status;
        }
        return litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            &edit, equal ? 0 : 1, original.start, original.start + original.length, post,
            r->selection.length, r->selection.start_affinity, r->selection.end_affinity,
            LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
            out_disposition, out_capability, out_measurement);
    }
    if (range->paragraph_scope && range->style_option)
    {
        return style_option_plan(allocator, range, name, length, work, out_plan, out_disposition,
                                 out_capability, out_measurement);
    }
    if (range->paragraph_scope)
    {
        litryn_authored_node_info scope;
        status = litryn_authored_result_node(r->result, range->scope_owner, &scope);
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (size_t i = 0; i < scope.origin_count; ++i)
        {
            litryn_authored_origin origin;
            status = litryn_authored_result_origin(r->result, range->scope_owner, i, &origin);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.role != LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
            {
                continue;
            }
            /* The style becomes the block's subject, written first without its name. */
            litryn_spelling opening;
            litryn_spelling_init(&opening, allocator);
            size_t at;
            status = style_first(r, origin, NULL, name, length, &opening, &at);
            if (status == LITRYN_OK)
            {
                const litryn_authored_plan_edit edit = {at, 0, (const unsigned char *)opening.bytes,
                                                        opening.length};
                status = litryn_authored_plan_batch(
                    allocator,
                    (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                                 r->expected_length},
                    &edit, 1, edit.start, edit.start, r->selection.start + edit.insert_length,
                    r->selection.length, r->selection.start_affinity, r->selection.end_affinity,
                    LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
                    out_disposition, out_capability, out_measurement);
            }
            litryn_spelling_destroy(&opening);
            return status;
        }
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The current projection proves this whole Paragraph, including retained
     * wrappers and comments. Never wrap individual Text fragments: that would
     * create several paragraph scopes and change their flow. Native callers
     * separately prove that this covers exactly one current semantic paragraph. */
    litryn_authored_edit_capability extent;
    size_t start, end;
    bool comment;
    status = paragraph_place(range, &start, &end, &comment, &extent, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (extent != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(extent, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    litryn_spelling opening;
    litryn_spelling_init(&opening, allocator);
    status = litryn_spelling_add(&opening, "\\block(");
    status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
    status = status == LITRYN_OK ? litryn_spelling_add(&opening, "){") : status;
    const litryn_authored_plan_edit edits[] = {
        {.start = start,
         .insert = (const unsigned char *)opening.bytes,
         .insert_length = opening.length},
        {.start = end,
         .insert = (const unsigned char *)(comment ? "\n}" : "}"),
         .insert_length = comment ? 2 : 1}};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = status == LITRYN_OK ? litryn_edit_command_batch_check(r->source, r->syntax, edits, 2,
                                                                   &work, &capability)
                                 : status;
    size_t post = 0;
    if (status == LITRYN_OK && capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                         out_capability, out_measurement);
    }
    else if (status == LITRYN_OK &&
             !litryn_edit_add_size(r->selection.start, opening.length, &post))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            edits, 2, start, end, post, r->selection.length, r->selection.start_affinity,
            r->selection.end_affinity, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
            out_measurement);
    }
    litryn_spelling_destroy(&opening);
    return status;
}

litryn_authored_handle litryn_authored_paragraph_scope(const litryn_authored_format_range *range)
{
    return range && range->paragraph_scope ? range->scope_owner : litryn_authored_handle_null();
}

litryn_result litryn_authored_paragraph_extent(const litryn_authored_format_range *range,
                                               size_t *out_start, size_t *out_end,
                                               bool *out_comment)
{
    if (!range || range->count != 1 || range->owner_count != 1 || !out_start || !out_end ||
        !out_comment)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    if (range->paragraph_scope)
    {
        litryn_authored_origin own;
        const litryn_result status = litryn_edit_node_whole(r->result, range->scope_owner, &own);
        if (status != LITRYN_OK || own.source_entry)
        {
            return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *out_start = own.start;
        *out_end = own.start + own.length;
        *out_comment = false;
        return LITRYN_OK;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability;
    const litryn_result status =
        paragraph_place(range, out_start, out_end, out_comment, &capability, &work);
    return status == LITRYN_OK && capability != LITRYN_AUTHORED_EDIT_CAPABLE
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : status;
}

size_t litryn_authored_header_body(const litryn_syntax_tree *syntax, size_t at)
{
    litryn_authored_edit_measurement work = {0};
    size_t child;
    if (!syntax || litryn_edit_leaf_at(syntax, at, &child, &work) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    for (size_t entry = litryn_syntax_parent_entry(syntax, child); entry != LITRYN_SYNTAX_NONE;
         child = entry, entry = litryn_syntax_parent_entry(syntax, entry))
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(syntax, entry);
        if (record->as.node.kind != LITRYN_SYNTAX_CONSTRUCT)
        {
            continue;
        }
        const litryn_syntax_record *part = litryn_syntax_record_at(syntax, child);
        if (part->as.node.kind == LITRYN_SYNTAX_CONTENT)
        {
            return SIZE_MAX; /* In a body: its text is reached directly. */
        }
        /* Its first body after the part holding `at`, the records in order of their starts. */
        const size_t depth = record->as.node.depth;
        for (size_t next = child + 1; next < syntax->records.count; ++next)
        {
            const litryn_syntax_record *later = litryn_syntax_record_at(syntax, next);
            if (later->type != LITRYN_SYNTAX_RECORD_NODE)
            {
                continue;
            }
            if (later->as.node.depth <= depth)
            {
                return SIZE_MAX;
            }
            if (later->as.node.depth == depth + 1 && later->as.node.kind == LITRYN_SYNTAX_CONTENT)
            {
                /* Past its opening brace, its first child. */
                const litryn_syntax_record *brace = next + 1 < syntax->records.count
                                                        ? litryn_syntax_record_at(syntax, next + 1)
                                                        : NULL;
                const bool opener = brace && brace->type == LITRYN_SYNTAX_RECORD_NODE &&
                                    brace->as.node.depth == depth + 2 &&
                                    brace->as.node.kind == LITRYN_SYNTAX_TOKEN;
                return litryn_edit_record_start(syntax, next) +
                       (opener ? brace->as.node.length : 0);
            }
        }
        return SIZE_MAX;
    }
    return SIZE_MAX;
}

/* How long each delimiter of the body `whole` is, a brace or a literal group's `[[`: 0 for what
 * is no body. */
static litryn_result body_delimiter(const litryn_authored_paragraph_text_request *r,
                                    const litryn_authored_origin *whole, size_t *length,
                                    litryn_authored_edit_measurement *work)
{
    size_t entry;
    const litryn_result status = litryn_edit_leaf_at(r->syntax, whole->start, &entry, work);
    const litryn_syntax_record *const leaf =
        status == LITRYN_OK ? litryn_syntax_record_at(r->syntax, entry) : NULL;
    *length = leaf && leaf->type == LITRYN_SYNTAX_RECORD_NODE &&
                      leaf->as.node.kind == LITRYN_SYNTAX_TOKEN &&
                      litryn_edit_record_start(r->syntax, entry) == whole->start &&
                      leaf->as.node.length <= whole->length / 2
                  ? leaf->as.node.length
                  : 0;
    return status;
}

litryn_result litryn_authored_paragraph_header_range_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    const litryn_authored_paragraph_header *header, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !range || !header || header->count > 2 ||
        (header->opening_length && !header->opening) ||
        (range->paragraph_scope && !header->within ? header->opening_length != 0
                                                   : header->count != 0) ||
        (header->within && !header->opening_length) || !out_plan || !out_disposition ||
        !out_capability)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t header_count = header->count;
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (r->syntax->publication != range->syntax_publication)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    if (range->count != 1 || range->owner_count != 1 ||
        range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const format_paragraph *p = &range->paragraphs[0];
    if (p->start != p->current.visible_start || p->end != p->current.visible_end ||
        p->start == p->end)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    litryn_authored_plan_edit edits[2] = {{0}};
    size_t count = 0;
    size_t post = r->selection.start;
    size_t first = post;
    size_t end = post + r->selection.length;
    if (range->paragraph_scope && !header->within)
    {
        litryn_authored_node_info scope;
        status = litryn_authored_result_node(r->result, range->scope_owner, &scope);
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_authored_origin arguments = {0};
        litryn_authored_origin name = {0};
        bool emptied = false; /* Its last option goes, and with it the list. */
        for (size_t i = 0; i < scope.origin_count; ++i)
        {
            litryn_authored_origin origin;
            status = litryn_authored_result_origin(r->result, range->scope_owner, i, &origin);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (origin.role == LITRYN_AUTHORED_ORIGIN_ARGUMENT_LIST)
            {
                if (arguments.length)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                arguments = origin;
            }
            else if (origin.role == LITRYN_AUTHORED_ORIGIN_NAME)
            {
                name = origin;
            }
        }
        /* Without a list, the one edit writes one right after the name: `\\block(…){`. */
        const bool listless = !arguments.length && name.length && header_count == 1 &&
                              header->edits[0].start == name.start + name.length &&
                              header->edits[0].delete_length == 0 &&
                              header->edits[0].insert_length >= 2 && header->edits[0].insert &&
                              ((const unsigned char *)header->edits[0].insert)[0] == '(';
        if (header_count && arguments.length < 2 && !listless)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        count = header_count;
        for (size_t i = 0; i < count; ++i)
        {
            edits[i] = (litryn_authored_plan_edit){
                header->edits[i].start, header->edits[i].delete_length, header->edits[i].insert,
                header->edits[i].insert_length};
            /* An edit stays inside the parentheses, or removes the whole list when its last
             * option goes: a scope's body ends its name. */
            const bool whole = edits[i].start == arguments.start &&
                               edits[i].delete_length == arguments.length &&
                               edits[i].insert_length == 0;
            emptied = whole && count == 1;
            if ((!whole && !listless &&
                 (edits[i].start <= arguments.start ||
                  edits[i].start - arguments.start >= arguments.length ||
                  edits[i].delete_length >
                      arguments.length - 1 - (edits[i].start - arguments.start))) ||
                (edits[i].insert_length && !edits[i].insert) ||
                edits[i].start > r->selection.start ||
                edits[i].delete_length > r->selection.start - edits[i].start ||
                edits[i].delete_length > post ||
                edits[i].insert_length > SIZE_MAX - (post - edits[i].delete_length))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            post = post - edits[i].delete_length + edits[i].insert_length;
        }
        const litryn_authored_text_edit_request request = {.source = r->source,
                                                           .syntax = r->syntax,
                                                           .result = r->result,
                                                           .source_id = r->source_id,
                                                           .expected_revision =
                                                               r->expected_revision,
                                                           .expected_length = r->expected_length};
        litryn_authored_construct_info construct = {0};
        status = emptied
                     ? litryn_authored_result_construct(r->result, range->scope_owner, &construct)
                     : LITRYN_OK;
        /* A \\block, not a \\quote, \\title or \\author: those say what their text is. */
        bool element = construct.core_form != LITRYN_AUTHORED_CORE_BLOCK || !construct.has_name;
        if (status == LITRYN_OK && !element)
        {
            status = style_named_option(&request, construct.name, &element, &work);
        }
        if (status == LITRYN_OK && !element)
        {
            litryn_source_edit round[2];
            size_t rounds;
            bool alone;
            status =
                litryn_authored_call_unwrap(&request, range->scope_owner, round, &rounds, &alone);
            const size_t selected = r->selection.start + r->selection.length;
            if (status == LITRYN_OK && rounds == 2 &&
                round[0].start + round[0].delete_length <= r->selection.start &&
                round[1].start >= selected)
            {
                count = 2;
                for (size_t i = 0; i < count; ++i)
                {
                    edits[i] = (litryn_authored_plan_edit){.start = round[i].start,
                                                           .delete_length = round[i].delete_length};
                }
                post = r->selection.start - round[0].delete_length;
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (count)
        {
            first = edits[0].start;
            end = edits[count - 1].start + edits[count - 1].delete_length;
        }
    }
    else if (header->opening_length)
    {
        const size_t opening = header->opening_length;
        bool comment;
        if (!header->within)
        {
            litryn_authored_edit_capability extent;
            status = paragraph_place(range, &first, &end, &comment, &extent, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (extent != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return litryn_edit_unsupported(extent, work, out_plan, out_disposition,
                                               out_capability, out_measurement);
            }
        }
        else
        {
            litryn_authored_origin whole = p->current.paragraph;
            /* Its own scope's paragraph is that scope's body: the opening goes inside its
             * delimiters. */
            size_t delimiter = 0;
            status = body_delimiter(r, &whole, &delimiter, &work);
            if (status != LITRYN_OK || !delimiter)
            {
                return status != LITRYN_OK ? status : LITRYN_ERROR_INVALID_ARGUMENT;
            }
            whole.start += delimiter;
            whole.length -= 2 * delimiter;
            /* `\\block(x){` on a line of its own: the heading starts at its text. */
            for (unsigned char byte = ' ';
                 status == LITRYN_OK && whole.length &&
                 (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r');)
            {
                status = litryn_source_copy(r->source, r->expected_revision, whole.start, 1, &byte);
                ++work.context_bytes_inspected;
                if (status == LITRYN_OK &&
                    (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r'))
                {
                    ++whole.start;
                    --whole.length;
                }
            }
            first = whole.start;
            status = status == LITRYN_OK
                         ? paragraph_closer(r, first, first + whole.length, &end, &comment, &work)
                         : status;
        }
        /* `Aa | Bb`: the cells' texts are `Aa` and `Bb`, the spaces round the `|` the row's. */
        while (status == LITRYN_OK && range->bare_cell && !comment && end > first + 1)
        {
            unsigned char byte;
            status = litryn_source_copy(r->source, r->expected_revision, end - 1, 1, &byte);
            ++work.context_bytes_inspected;
            if (status != LITRYN_OK || (byte != ' ' && byte != '\t'))
            {
                break;
            }
            --end;
        }
        while (status == LITRYN_OK && range->bare_cell && first + 1 < end &&
               first < r->selection.start)
        {
            unsigned char byte;
            status = litryn_source_copy(r->source, r->expected_revision, first, 1, &byte);
            ++work.context_bytes_inspected;
            if (status != LITRYN_OK || (byte != ' ' && byte != '\t'))
            {
                break;
            }
            ++first;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        edits[0] = (litryn_authored_plan_edit){first, 0, header->opening, opening};
        edits[1] = (litryn_authored_plan_edit){
            end, 0, (const unsigned char *)(comment ? "\n}" : "}"), comment ? 2u : 1u};
        count = 2;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        status =
            litryn_edit_command_batch_check(r->source, r->syntax, edits, count, &work, &capability);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                           out_capability, out_measurement);
        }
        if (opening > SIZE_MAX - post)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        post += opening;
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, first, end, post, r->selection.length, r->selection.start_affinity,
        r->selection.end_affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT,
        work, out_plan, out_disposition, out_capability, out_measurement);
}
