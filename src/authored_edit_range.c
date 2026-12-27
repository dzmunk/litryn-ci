#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "source_cursor.h"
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
    litryn_authored_origin origin;
    size_t body_start;
    size_t body_end;
    size_t first;
    size_t last;
    litryn_authored_format_range *range = NULL;
    const litryn_authored_handle body = scope->content;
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
    status =
        litryn_edit_content_interior(&scoped, *scope, &body_start, &body_end, &work, &capability);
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
        query.text = index == first  ? r->text
                     : index == last ? request->last_text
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
    if (status == LITRYN_OK && (work.authored_records_inspected > scope->records ||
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

/* A table, list or figure written on its own lines after other text is a standalone construct in
 * its Content, not a Paragraph (LANGUAGE §8): the text stands in a Paragraph of its body,
 * through any such construct nested in it (a row or an item on its own lines is one too, so the
 * Paragraph found may be a bare cell's own, in its row's Content). Edits planned there take the
 * outcomes of the same table held in a Paragraph (table_cell_deletion, table_row_lines_deletion).
 * `content` and `child` move to that body and Paragraph; `child` is left as it was when no core
 * scope leads to one. */
static litryn_result standalone_paragraph(const litryn_authored_result *result,
                                          litryn_authored_handle *content,
                                          litryn_authored_handle *child, size_t start,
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
            return LITRYN_OK;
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
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH)
        {
            /* No Paragraph: a table, list or figure standing on its own lines is looked into. */
            status = litryn_edit_include_edit_measurement(&work, acquired);
            acquired = (litryn_authored_edit_measurement){0};
            if (status == LITRYN_OK)
            {
                status = standalone_paragraph(request->result, &inner[side], &query.paragraph,
                                              origin.start, &work);
            }
            if (status == LITRYN_OK && !litryn_authored_handle_equal(query.paragraph, paragraph))
            {
                litryn_authored_profile_projection_destroy(context.projection);
                context = (litryn_authored_formatted_text){0};
                paragraph = query.paragraph;
                inner_scope.content = inner[side];
                capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                status = litryn_edit_scoped_formatted_text_query(allocator, &query, &inner_scope,
                                                                 &context, &capability, &acquired);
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
