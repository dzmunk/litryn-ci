#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include "command_names.h"
#include "held_text.h"
#include "presentation_value.h"
#include "source_cursor.h"
#include "syntax_internal.h"
#include "utf8.h"
#include <string.h>

typedef struct format_paragraph
{
    litryn_authored_formatted_text current;
    litryn_authored_handle owner;
    size_t start, end, syntax_entry, body_index;
} format_paragraph;

struct litryn_authored_format_range
{
    litryn_allocator allocator;
    litryn_authored_format_range_request request;
    size_t count, allocation_size;
    litryn_authored_handle body;
    size_t first_owner, owner_count;
    litryn_authored_origin edges[2];
    bool edge_marker[2];
    bool persistent_right; /* Scoped native breaks never publish an interior vacancy. */

    litryn_u64 syntax_publication;
    bool paragraph_scope;
    litryn_authored_handle scope_owner;
    litryn_authored_origin paragraph_style; /* Proved existing symbol; zero means new scope. */
    /* A scope only a composition change writes (paragraph_scope_range_create): a paragraph style
     * refuses it. */
    bool composition_only;
    /* A list item's, a caption's or a cell's scope: its paragraph style is its own `style:`
     * option, which a new style is written as (LANGUAGE §6), not a subject. */
    bool style_option;
    /* A bare table cell's paragraph (paragraph_scope_range_create on its row): its new scope
     * closes before the spaces that part its text from the next `|` (LANGUAGE §8). */
    bool bare_cell;
    format_paragraph paragraphs[];
};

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

litryn_result litryn_authored_format_range_atoms(const litryn_authored_format_range *range,
                                                 bool *out_atoms,
                                                 litryn_authored_edit_measurement *work)
{
    if (range == NULL || out_atoms == NULL || work == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_atoms = false;
    for (size_t i = 0; i < range->count && !*out_atoms; ++i)
    {
        const litryn_authored_profile_projection *projection =
            range->paragraphs[i].current.projection;
        const size_t events = litryn_authored_profile_projection_event_count(projection);
        for (size_t k = 0; k < events && !*out_atoms; ++k)
        {
            litryn_authored_profile_event event;
            const litryn_result status =
                litryn_authored_profile_projection_event(projection, k, &event);
            ++work->profile_events_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            *out_atoms = event.kind == LITRYN_AUTHORED_PROFILE_ATOM;
        }
    }
    return LITRYN_OK;
}

static litryn_result format_child(const litryn_authored_result *result, litryn_authored_handle body,
                                  size_t index, litryn_authored_handle *child,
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
        status = format_child(result, body, mid, &child, &here, work);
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
        status = format_child(result, body, low, &child, &origin, work);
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
        status = format_child(r->result, body, index, &child, &origin, &work);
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
static litryn_result child_before(const litryn_authored_result *result,
                                  litryn_authored_handle content, size_t count, size_t start,
                                  size_t *out, litryn_authored_edit_measurement *work)
{
    size_t low = 0;
    size_t high = count;
    while (low < high)
    {
        size_t mid = low + (high - low) / 2;
        litryn_authored_handle child;
        litryn_authored_origin here;
        litryn_result status = format_child(result, content, mid, &child, &here, work);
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
            status = child_before(result, at, info.child_count, start, &low, work);
            litryn_authored_handle inner;
            litryn_authored_origin here;
            if (status != LITRYN_OK || !low)
            {
                return status;
            }
            status = format_child(result, at, low - 1, &inner, &here, work);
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
            status = child_before(result, inner, inner_info.child_count, start, &low, work);
        }
        litryn_authored_origin here;
        if (status != LITRYN_OK || !low)
        {
            return status;
        }
        body = inner;
        status = format_child(result, inner, low - 1, &at, &here, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    return LITRYN_OK;
}

/* The cell holding source position `at`: the innermost written cell or bare-cell row containing
 * it, with, for a row, how many of its `|` stand before `at`; none outside every table. */
typedef struct cell_place
{
    litryn_authored_handle owner;
    size_t part;
    bool table;
} cell_place;

static bool strictly_inside(litryn_authored_origin o, size_t at)
{
    return !o.source_entry && o.start < at && at - o.start < o.length;
}

static litryn_result cell_at(const litryn_authored_result *result, litryn_authored_handle content,
                             size_t at, cell_place *out)
{
    *out = (cell_place){litryn_authored_handle_null(), 0, false};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle node = content, row = litryn_authored_handle_null();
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
            litryn_authored_handle body = litryn_authored_handle_null();
            for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
            {
                litryn_authored_entry entry;
                litryn_authored_origin whole;
                status = litryn_authored_result_entry(result, node, e, &entry);
                if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                {
                    status = litryn_edit_node_whole(result, entry.target, &whole);
                    if (status == LITRYN_OK && strictly_inside(whole, at))
                    {
                        body = entry.target;
                    }
                }
            }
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
                *out = (cell_place){node, 0, true};
            }
            else if (core == LITRYN_AUTHORED_CORE_ROW)
            {
                *out = (cell_place){node, 0, true};
                row = body;
            }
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
                status = format_child(result, node, i, &child, &whole, &work);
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
        size_t low = 0;
        status = child_before(result, node, info.child_count, at, &low, &work);
        litryn_authored_handle child;
        litryn_authored_origin whole;
        if (status != LITRYN_OK || !low)
        {
            return status;
        }
        status = format_child(result, node, low - 1, &child, &whole, &work);
        if (status != LITRYN_OK || !strictly_inside(whole, at))
        {
            return status;
        }
        node = child;
    }
    return LITRYN_OK;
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
    *out_same = status == LITRYN_OK && a.table && b.table &&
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
        status = child_before(request->result, scope.content, body.child_count, origin.start, &low,
                              &work);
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
        status = format_child(request->result, scope.content, low - 1, &paragraph, &here, &work);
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

/* Deletion across a block's paragraphs. A \block body's paragraphs are transparent flow in the
 * root Paragraph holding the block: Text and ParagraphSeparator children of one Content, not
 * Paragraph nodes, so the format range (one projected segment per Paragraph) cannot hold them. */
static litryn_result flow_byte(const litryn_authored_text_edit_request *r, size_t at,
                               unsigned char *out, litryn_authored_edit_measurement *work)
{
    ++work->context_bytes_inspected;
    ++work->source_bytes_copied;
    return litryn_source_copy(r->source, r->expected_revision, at, 1, out);
}

static bool flow_space(unsigned char byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

/* Whether [from, to) holds whitespace only. */
static litryn_result flow_blank(const litryn_authored_text_edit_request *r, size_t from, size_t to,
                                bool *out, litryn_authored_edit_measurement *work)
{
    *out = true;
    for (size_t at = from; at < to && *out; ++at)
    {
        unsigned char byte;
        const litryn_result status = flow_byte(r, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out = flow_space(byte);
    }
    return LITRYN_OK;
}

/* The child of `owner` holding byte `at` (its whole origin), or null. */
static litryn_result flow_child(const litryn_authored_result *result, litryn_authored_handle owner,
                                size_t at, litryn_authored_handle *out, size_t *index,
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
        status = format_child(result, owner, mid, &child, &whole, work);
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
        status = format_child(result, owner, low - 1, &child, &whole, work);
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
static litryn_result flow_cut(const litryn_authored_text_edit_request *r,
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
static litryn_result flow_text(const litryn_authored_result *result, litryn_authored_handle text,
                               bool *out, litryn_authored_edit_measurement *work)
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

/* A flow and the scopes around it, down from the root Paragraph: level 0 is that Paragraph, each
 * further level the body of a scope written in the level above. A \block's body is a paragraph
 * scope, its braces paragraph edges; a \format family scope's body and a fixed wrapper's (\strong,
 * \emph, \strike, a prose script: its own children) are inline, the paragraph they are in going
 * on outside them. */
typedef struct flow_level
{
    litryn_authored_handle owner;
    size_t index;                  /* The child holding the next level, or the Text sought. */
    size_t start, end;             /* Between the scope's delimiters (level 0: its whole). */
    size_t whole_start, whole_end; /* The scope's whole construct in the level above. */
    bool inline_scope;
} flow_level;

enum
{
    FLOW_LEVELS = 32
};

typedef struct flow_path
{
    flow_level level[FLOW_LEVELS];
    size_t count;
} flow_path;

/* Whether child `node` is a scope flow goes into: *out_body its body (a fixed wrapper's is its own
 * children), null for any other child, and whether that body is inline. */
static litryn_result flow_scope(const litryn_authored_result *result, litryn_authored_handle node,
                                litryn_authored_handle *out_body, bool *out_inline,
                                litryn_authored_edit_measurement *work)
{
    *out_body = litryn_authored_handle_null();
    *out_inline = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind == LITRYN_AUTHORED_STRONG || info.kind == LITRYN_AUTHORED_EMPHASIS ||
        info.kind == LITRYN_AUTHORED_STRIKE || info.kind == LITRYN_AUTHORED_UNDERLINE ||
        info.kind == LITRYN_AUTHORED_SUPERSCRIPT || info.kind == LITRYN_AUTHORED_SUBSCRIPT)
    {
        if (!info.flags && !info.issue_count)
        {
            *out_body = node;
            *out_inline = true;
        }
        return LITRYN_OK;
    }
    litryn_authored_construct_info construct = {0};
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        status = litryn_authored_result_construct(result, node, &construct);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_BLOCK &&
         construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
         construct.core_form != LITRYN_AUTHORED_CORE_LINK))
    {
        return status;
    }
    for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out_body = entry.target;
        }
    }
    *out_inline = construct.core_form != LITRYN_AUTHORED_CORE_BLOCK;
    return status;
}

/* Scope body `owner`'s interior, between its open and close delimiters; *found false where it has
 * no such clean pair. */
static litryn_result flow_interior(const litryn_authored_result *result,
                                   litryn_authored_handle owner, size_t *out_start, size_t *out_end,
                                   bool *found, litryn_authored_edit_measurement *work)
{
    *found = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, owner, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.flags || info.issue_count)
    {
        return status;
    }
    litryn_authored_origin open = {0}, close = {0}, body = {0};
    size_t roles = 0;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        litryn_authored_origin origin;
        status = litryn_authored_result_origin(result, owner, i, &origin);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || origin.source_entry)
        {
            return status;
        }
        if (origin.role == LITRYN_AUTHORED_ORIGIN_OPEN_DELIMITER)
        {
            open = origin;
            ++roles;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_CLOSE_DELIMITER)
        {
            close = origin;
            ++roles;
        }
        else if (origin.role == LITRYN_AUTHORED_ORIGIN_BODY)
        {
            body = origin;
            ++roles;
        }
    }
    *found = roles == 3 && open.length && close.length && open.start + open.length == body.start &&
             body.start + body.length == close.start;
    *out_start = body.start;
    *out_end = close.start;
    return LITRYN_OK;
}

/* The flow down from `scope`'s child holding `first` to the deepest level whose children hold
 * `first` and `last` apart, or hold `node` itself (*found); *out_last is the child holding `last`
 * there. */
static litryn_result flow_locate(const litryn_authored_text_edit_request *r,
                                 litryn_authored_content_scope scope, size_t first, size_t last,
                                 litryn_authored_handle node, flow_path *path, size_t *out_last,
                                 bool *found, litryn_authored_edit_measurement *work)
{
    *found = false;
    path->count = 0;
    litryn_authored_handle owner;
    size_t index = 0;
    litryn_authored_origin whole = {0};
    litryn_result status = flow_child(r->result, scope.content, first, &owner, &index, work);
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(owner))
    {
        status = litryn_edit_node_whole(r->result, owner, &whole);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(owner) || whole.source_entry)
    {
        return status;
    }
    path->level[0] = (flow_level){.owner = owner,
                                  .start = whole.start,
                                  .end = whole.start + whole.length,
                                  .whole_start = whole.start,
                                  .whole_end = whole.start + whole.length};
    path->count = 1;
    for (;;)
    {
        flow_level *level = &path->level[path->count - 1];
        litryn_authored_handle a, b;
        status = flow_child(r->result, level->owner, first, &a, &level->index, work);
        if (status == LITRYN_OK)
        {
            status = flow_child(r->result, level->owner, last, &b, out_last, work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(a) ||
            !litryn_authored_handle_is_valid(b))
        {
            return status;
        }
        if (!litryn_authored_handle_equal(a, b) || litryn_authored_handle_equal(a, node))
        {
            *found = true;
            return LITRYN_OK;
        }
        if (path->count == FLOW_LEVELS)
        {
            return LITRYN_OK;
        }
        flow_level next = {.owner = litryn_authored_handle_null()};
        bool interior = false;
        status = flow_scope(r->result, a, &next.owner, &next.inline_scope, work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner))
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, work);
        }
        if (status == LITRYN_OK && interior)
        {
            status = litryn_edit_node_whole(r->result, a, &whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || whole.source_entry)
        {
            return status;
        }
        next.whole_start = whole.start;
        next.whole_end = whole.start + whole.length;
        path->level[path->count++] = next;
    }
}

/* Whether only whitespace lies between `at`, in level `k`, and its paragraph's edge on one side
 * (`backward`: before it): a ParagraphSeparator child (*separated), else the level's interior
 * edge, past which an inline level's paragraph goes on in the level above. */
static litryn_result flow_bound_blank(const litryn_authored_text_edit_request *r,
                                      const flow_path *path, size_t k, size_t at, bool backward,
                                      bool *blank, bool *separated,
                                      litryn_authored_edit_measurement *work)
{
    *blank = true;
    *separated = false;
    for (;;)
    {
        const flow_level *level = &path->level[k];
        litryn_authored_node_info info;
        litryn_result status = litryn_authored_result_node(r->result, level->owner, &info);
        ++work->authored_records_inspected;
        size_t low = 0;
        if (status == LITRYN_OK)
        {
            status = child_before(r->result, level->owner, info.child_count, at, &low, work);
        }
        size_t edge = backward ? level->start : level->end;
        /* Nearest first: a separator bounds the paragraph; anything but blank Text is its text. */
        const size_t first = backward ? low : (low ? low - 1 : 0);
        for (size_t step = 0; status == LITRYN_OK && step < info.child_count; ++step)
        {
            if (backward ? step >= first : first + step >= info.child_count)
            {
                break;
            }
            const size_t c = backward ? first - 1 - step : first + step;
            litryn_authored_handle child;
            litryn_authored_origin whole;
            litryn_authored_node_info kind;
            status = format_child(r->result, level->owner, c, &child, &whole, work);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &kind);
                ++work->authored_records_inspected;
            }
            if (status != LITRYN_OK || whole.source_entry)
            {
                *blank = false;
                return status;
            }
            const size_t end = whole.start + whole.length;
            if (backward ? whole.start >= at : end <= at)
            {
                continue;
            }
            if (kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                /* Only a body of paragraphs holds a clean one: a blank line in an inline body is a
                 * lowering error (LANGUAGE §12), bounding nothing here. */
                if (kind.flags || kind.issue_count || level->inline_scope)
                {
                    *blank = false;
                    return LITRYN_OK;
                }
                edge = backward ? end : whole.start;
                *separated = true;
                break;
            }
            if (kind.kind != LITRYN_AUTHORED_TEXT)
            {
                *blank = false;
                return LITRYN_OK;
            }
            status = backward
                         ? flow_blank(r, whole.start, at < end ? at : end, blank, work)
                         : flow_blank(r, at > whole.start ? at : whole.start, end, blank, work);
            if (status != LITRYN_OK || !*blank)
            {
                return status;
            }
        }
        if (status == LITRYN_OK)
        {
            status = backward ? flow_blank(r, edge, at, blank, work)
                              : flow_blank(r, at, edge, blank, work);
        }
        if (status != LITRYN_OK || !*blank || *separated || !level->inline_scope || !k)
        {
            return status;
        }
        at = backward ? level->whole_start : level->whole_end;
        --k;
    }
}

/* The byte beside `at`, in level `k`, on one side (`backward`: before it), out of an inline
 * level's interior into the level above; *edge at a paragraph scope's edge, where it is 0. */
static litryn_result flow_beside(const litryn_authored_text_edit_request *r, const flow_path *path,
                                 size_t k, size_t at, bool backward, unsigned char *byte,
                                 bool *edge, litryn_authored_edit_measurement *work)
{
    *byte = 0;
    *edge = false;
    for (;;)
    {
        const flow_level *level = &path->level[k];
        if (backward ? at > level->start : at < level->end)
        {
            return flow_byte(r, backward ? at - 1 : at, byte, work);
        }
        if (!level->inline_scope || !k)
        {
            *edge = true;
            return LITRYN_OK;
        }
        at = backward ? level->whole_start : level->whole_end;
        --k;
    }
}

/* The deletion [from, to) in level `k` of `path`, as written, or its replacement by the request's
 * typed text. A deletion of all of an inline scope's text deletes the scope (a whole paragraph in
 * one is all its text, as it holds no break); one is refused where it would leave a scope only
 * spaces inside a paragraph, two ordinary spaces collapsing, an ordinary space at a paragraph's
 * edge or `-` beside
 * `-`; a `join` refuses a space either side too (hidden at its paragraph's edge before). A `whole`
 * paragraph leaves `\blankline{}`. The caret stays at the deletion, beside what it touches: after
 * the kept text before it, else before the text after it, past a scope's delimiters to that text.
 * Typed text is encoded as typing writes it (explicit spaces where an ordinary one would merge or
 * hide at an edge), the caret after it. A join keeping two inline scopes apart puts the caret at
 * `kept`, the end of the earlier paragraph's text before the deletion (SIZE_MAX: none such). The
 * Unicode seams are the caller's to prove: the session reads them in the displayed text
 * (litryn_editor_delete_validate_text_seam). */
static litryn_result flow_remove(litryn_allocator allocator,
                                 const litryn_authored_text_edit_request *r, const flow_path *path,
                                 size_t k, size_t from, size_t to, bool whole, bool join,
                                 size_t kept, litryn_authored_content_scope scope,
                                 litryn_authored_edit_measurement work,
                                 litryn_authored_text_edit_plan **out_plan,
                                 litryn_authored_edit_disposition *out_disposition,
                                 litryn_authored_edit_capability *out_capability,
                                 litryn_authored_edit_measurement *out_measurement)
{
    const flow_level *level = &path->level[k];
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status = LITRYN_OK;
    const unsigned char *typed = r->replacement;
    const size_t typed_length = r->replacement_length;
    bool horizontal = false;
    if (typed_length && (join || !litryn_edit_replacement_valid(typed, typed_length, &horizontal)))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    /* Deleting all of an inline scope's text deletes the scope, and an enclosing one it leaves
     * empty in turn (EDITING "Inside fixed formatting"), with spaces it holds at
     * a whole paragraph's edges; one it would leave only spaces inside a paragraph refuses. */
    while (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && k &&
           level->inline_scope && !typed_length)
    {
        bool before = false, after = false;
        status = flow_blank(r, level->start, from, &before, &work);
        if (status == LITRYN_OK)
        {
            status = flow_blank(r, to, level->end, &after, &work);
        }
        if (status != LITRYN_OK || !before || !after)
        {
            break;
        }
        if (!whole && (from != level->start || to != level->end))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK;
            break;
        }
        from = level->whole_start;
        to = level->whole_end;
        level = &path->level[--k];
    }
    unsigned char left = 0, right = 0;
    bool left_edge = false, right_edge = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (!whole || typed_length))
    {
        status = flow_beside(r, path, k, from, true, &left, &left_edge, &work);
        if (status == LITRYN_OK)
        {
            status = flow_beside(r, path, k, to, false, &right, &right_edge, &work);
        }
        left_edge = left_edge || flow_space(left);
        right_edge = right_edge || flow_space(right);
        if (status == LITRYN_OK && !typed_length &&
            ((flow_space(right) && left_edge) || (flow_space(left) && right_edge) ||
             (left == '-' && right == '-') || (join && (flow_space(left) || flow_space(right)))))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        /* As typing over a range in one paragraph: a space typed after `-`, or text before an
         * opening brace, has no proof of its spelling here. */
        if (status == LITRYN_OK && typed_length &&
            ((litryn_edit_format_whitespace(typed[0]) && left == '-') || right == '{'))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    /* Typed text, encoded as typing writes it: explicit spaces where an ordinary one would merge
     * with a kept space or hide at a paragraph's edge, `\\|` in a row's body. */
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t encoded_capacity = 0, used = 0;
    bool pipe = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && typed_length)
    {
        status = litryn_edit_pipe(r->syntax, from, typed, typed_length, &pipe, &work);
        if (status == LITRYN_OK &&
            !litryn_edit_encode_literal(NULL, &encoded_capacity, typed, typed_length, left_edge,
                                        right_edge, pipe))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status == LITRYN_OK && encoded_capacity > sizeof(local))
        {
            status = litryn_edit_allocate_counted(allocator, encoded_capacity, 1, (void **)&encoded,
                                                  &work);
            if (status != LITRYN_OK)
            {
                encoded = local;
            }
        }
        if (status == LITRYN_OK)
        {
            (void)litryn_edit_encode_literal(encoded, &used, typed, typed_length, left_edge,
                                             right_edge, pipe);
            work.replacement_bytes_inspected = typed_length;
        }
    }
    static const unsigned char blank[] = "\\blankline{}";
    const bool blanked = whole && !typed_length;
    litryn_authored_plan_edit edit = {.start = from,
                                      .delete_length = to - from,
                                      .insert = typed_length ? encoded
                                                : blanked    ? blank
                                                             : NULL,
                                      .insert_length = typed_length ? used
                                                       : blanked    ? sizeof(blank) - 1
                                                                    : 0};
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.text_fragments_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (encoded != local)
        {
            litryn_deallocate(allocator, encoded, encoded_capacity, 1);
        }
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    const litryn_authored_edit_affinity affinity =
        typed_length || kept != SIZE_MAX ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
        : whole || left_edge             ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    size_t post = from;
    if (kept != SIZE_MAX)
    {
        post = kept; /* Before the deletion: unmoved by it. */
    }
    else if (typed_length)
    {
        post = from + used; /* After the typed text, inside the scope it was typed in. */
    }
    else if (!whole && affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        for (size_t j = k; j && path->level[j].inline_scope && post == path->level[j].start; --j)
        {
            post = path->level[j].whole_start;
        }
    }
    else if (!whole)
    {
        size_t at = to;
        for (size_t j = k; j && path->level[j].inline_scope && at == path->level[j].end; --j)
        {
            at = path->level[j].whole_end;
        }
        post = from + (at - to);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, encoded_capacity, 1);
    }
    if (status == LITRYN_OK && plan && blanked)
    {
        litryn_authored_plan_draft_get(plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* The inline scopes from `child`, a child of a flow, down to Text `text` at byte `at`, outermost
 * first (each a level as flow_locate makes them); *found false where another child stands between
 * (a block, a note, a literal group), and empty where `child` is `text`. */
static litryn_result flow_chain(const litryn_authored_text_edit_request *r,
                                litryn_authored_handle child, size_t at,
                                litryn_authored_handle text, flow_path *chain, bool *found,
                                litryn_authored_edit_measurement *work)
{
    *found = false;
    chain->count = 0;
    litryn_result status = LITRYN_OK;
    while (status == LITRYN_OK && litryn_authored_handle_is_valid(child))
    {
        if (litryn_authored_handle_equal(child, text))
        {
            *found = true;
            return LITRYN_OK;
        }
        if (chain->count == FLOW_LEVELS)
        {
            return LITRYN_OK;
        }
        flow_level next = {.owner = litryn_authored_handle_null()};
        bool interior = false;
        litryn_authored_origin whole = {0};
        status = flow_scope(r->result, child, &next.owner, &next.inline_scope, work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner) && next.inline_scope)
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, work);
        }
        if (status == LITRYN_OK && interior)
        {
            status = litryn_edit_node_whole(r->result, child, &whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || whole.source_entry)
        {
            return status;
        }
        next.whole_start = whole.start;
        next.whole_end = whole.start + whole.length;
        chain->level[chain->count] = next;
        status =
            flow_child(r->result, next.owner, at, &child, &chain->level[chain->count].index, work);
        ++chain->count;
    }
    return status;
}

/* Whether `node` may be deleted whole in a flow: clean Text (flow_text), or an inline scope
 * (flow_scope) holding only such children, `depth` levels down at most. */
static litryn_result flow_clean(const litryn_authored_text_edit_request *r,
                                litryn_authored_handle node, size_t depth, bool *clean,
                                litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind == LITRYN_AUTHORED_TEXT)
    {
        return status == LITRYN_OK ? flow_text(r->result, node, clean, work) : status;
    }
    *clean = false;
    litryn_authored_handle body = litryn_authored_handle_null();
    bool inline_body = false;
    status = flow_scope(r->result, node, &body, &inline_body, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body) || !inline_body || !depth)
    {
        return status;
    }
    status = litryn_authored_result_node(r->result, body, &info);
    ++work->authored_records_inspected;
    *clean = true;
    for (size_t c = 0; status == LITRYN_OK && *clean && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        status = format_child(r->result, body, c, &child, &whole, work);
        if (status == LITRYN_OK)
        {
            status = flow_clean(r, child, depth - 1, clean, work);
        }
    }
    return status;
}

/* Whether every child of `owner` wholly inside [from, to) may be deleted whole (flow_clean). */
static litryn_result flow_clean_span(const litryn_authored_text_edit_request *r,
                                     litryn_authored_handle owner, size_t from, size_t to,
                                     bool *clean, litryn_authored_edit_measurement *work)
{
    *clean = true;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, owner, &info);
    ++work->authored_records_inspected;
    for (size_t c = 0; status == LITRYN_OK && *clean && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        status = format_child(r->result, owner, c, &child, &whole, work);
        if (status == LITRYN_OK && !whole.source_entry && whole.start >= from &&
            whole.start + whole.length <= to)
        {
            status = flow_clean(r, child, FLOW_LEVELS, clean, work);
        }
    }
    return status;
}

/* A deletion, or its replacement by typed text, from Text inside inline scopes of a flow's child
 * across one or more separators into another child (`left` and `right`: the scopes from each
 * child down to its Text, outermost first; one may be empty, the child the Text). Each side keeps
 * its scopes and their remaining text, apart (`\\strong{a[b}⏎⏎\\emph{c]d}` leaves
 * `\\strong{a}\\emph{d}`, as across root paragraphs); a scope left no text goes, and an enclosing
 * one it empties, as in one paragraph, while one left only spaces refuses; typed text keeps the
 * scope it is typed in (all of `\\strong{[ab}…` typed over leaves `\\strong{x}`). Its edits: the
 * text after the start in each scope on the left, the children between the two at level `k`, the
 * text before the end in each scope on the right; braces and headers between stay as written. Typed
 * text goes where the deletion starts. With neither side keeping scoped text, *handled is false
 * and [*from, *to) at level k is the caller's plain flow deletion. Spaces as flow_remove. */
static litryn_result
flow_remove_nested(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                   const flow_path *path, size_t k, const flow_path *left, const flow_path *right,
                   size_t *from, size_t *to, bool *handled, litryn_authored_content_scope scope,
                   litryn_authored_edit_measurement work, litryn_authored_text_edit_plan **out_plan,
                   litryn_authored_edit_disposition *out_disposition,
                   litryn_authored_edit_capability *out_capability,
                   litryn_authored_edit_measurement *out_measurement)
{
    *handled = false;
    litryn_authored_plan_edit edits[2 * FLOW_LEVELS + 1];
    litryn_authored_plan_edit tail[FLOW_LEVELS];
    size_t count = 0, tails = 0;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status = LITRYN_OK;
    /* Typed text keeps the scope it is typed in, as typing over all of a wrapper's text does. */
    bool kept[2] = {r->replacement_length != 0, false};
    size_t at[2] = {*from, *to};
    for (size_t side = 0; side < 2; ++side)
    {
        const flow_path *chain = side ? right : left;
        for (size_t m = chain->count; status == LITRYN_OK && m-- > 0;)
        {
            const flow_level *level = &chain->level[m];
            const size_t a = side ? level->start : at[0];
            const size_t b = side ? at[1] : level->end;
            if (!kept[side])
            {
                bool blank = false;
                status = side ? flow_blank(r, b, level->end, &blank, &work)
                              : flow_blank(r, level->start, a, &blank, &work);
                if (status == LITRYN_OK && blank)
                {
                    if (side ? b != level->end : a != level->start)
                    {
                        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK;
                        break;
                    }
                    at[side] = side ? level->whole_end : level->whole_start;
                    continue;
                }
                kept[side] = true;
            }
            bool clean = false;
            if (status == LITRYN_OK)
            {
                status = flow_clean_span(r, level->owner, a, b, &clean, &work);
            }
            if (status == LITRYN_OK && !clean)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                break;
            }
            if (a < b)
            {
                const litryn_authored_plan_edit edit = {.start = a, .delete_length = b - a};
                if (side)
                {
                    tail[tails++] = edit;
                }
                else
                {
                    edits[count++] = edit;
                }
            }
            at[side] = side ? level->whole_start : level->whole_end;
        }
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *handled = true;
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    *from = at[0];
    *to = at[1];
    if (!kept[0] && !kept[1])
    {
        return LITRYN_OK;
    }
    *handled = true;
    edits[count++] = (litryn_authored_plan_edit){.start = at[0], .delete_length = at[1] - at[0]};
    while (tails)
    {
        edits[count++] = tail[--tails];
    }
    /* The kept bytes the edits bring together: a kept side's text beside its first or last edit,
     * else the byte beside the flow child's place, past an inline level's braces. */
    const size_t first = edits[0].start;
    const size_t last = edits[count - 1].start + edits[count - 1].delete_length;
    unsigned char before = 0, after = 0;
    bool left_edge = false, right_edge = false;
    status = kept[0] ? flow_byte(r, first - 1, &before, &work)
                     : flow_beside(r, path, k, at[0], true, &before, &left_edge, &work);
    if (status == LITRYN_OK)
    {
        status = kept[1] ? flow_byte(r, last, &after, &work)
                         : flow_beside(r, path, k, at[1], false, &after, &right_edge, &work);
    }
    left_edge = left_edge || flow_space(before);
    right_edge = right_edge || flow_space(after);
    const unsigned char *typed = r->replacement;
    const size_t typed_length = r->replacement_length;
    bool horizontal = false;
    if (status == LITRYN_OK && typed_length &&
        !litryn_edit_replacement_valid(typed, typed_length, &horizontal))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT;
    }
    if (status == LITRYN_OK && !typed_length &&
        ((flow_space(after) && left_edge) || (flow_space(before) && right_edge)))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    if (status == LITRYN_OK && typed_length &&
        ((litryn_edit_format_whitespace(typed[0]) && before == '-') || after == '{'))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t encoded_capacity = 0, used = 0;
    bool pipe = false;
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && typed_length)
    {
        status = litryn_edit_pipe(r->syntax, first, typed, typed_length, &pipe, &work);
        if (status == LITRYN_OK &&
            !litryn_edit_encode_literal(NULL, &encoded_capacity, typed, typed_length, left_edge,
                                        right_edge, pipe))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status == LITRYN_OK && encoded_capacity > sizeof(local))
        {
            status = litryn_edit_allocate_counted(allocator, encoded_capacity, 1, (void **)&encoded,
                                                  &work);
            if (status != LITRYN_OK)
            {
                encoded = local;
            }
        }
        if (status == LITRYN_OK)
        {
            (void)litryn_edit_encode_literal(encoded, &used, typed, typed_length, left_edge,
                                             right_edge, pipe);
            work.replacement_bytes_inspected = typed_length;
            edits[0].insert = encoded;
            edits[0].insert_length = used;
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status =
            litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.text_fragments_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (encoded != local)
        {
            litryn_deallocate(allocator, encoded, encoded_capacity, 1);
        }
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    /* The caret after the kept text before the deletion (and the typed text), else before the kept
     * text after it, inside its scope. */
    size_t post = first + used;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    if (!kept[0] && !typed_length)
    {
        post = last;
        for (size_t i = 0; i < count; ++i)
        {
            post -= edits[i].delete_length;
        }
        affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, first, last, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, encoded_capacity, 1);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_flow_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scope.records || !scope.bytes || r->expected_length > scope.bytes ||
        r->selection.start > r->expected_length ||
        r->selection.length > r->expected_length - r->selection.start)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    size_t from = r->selection.start, to = from + r->selection.length;
    litryn_authored_origin a, b;
    status = litryn_edit_node_whole(r->result, r->target, &a);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(r->result, last_text, &b);
    }
    work.authored_records_inspected += 2;
    if (status != LITRYN_OK || a.source_entry || b.source_entry)
    {
        return status;
    }
    /* Down from the scope's Paragraph through \block, \format and fixed wrapper bodies to the flow
     * whose children hold the two Texts apart (or one Text, for a whole paragraph). */
    flow_path path;
    size_t j = 0;
    bool found = false;
    status = flow_locate(r, scope, a.start, b.start, r->target, &path, &j, &found, &work);
    if (status != LITRYN_OK || !found || path.count < 2)
    {
        return status; /* Root text: the format range plans it. */
    }
    const size_t k = path.count - 1;
    const flow_level *level = &path.level[k];
    const size_t i = level->index;
    litryn_authored_handle ci, cj;
    litryn_authored_origin unused;
    status = format_child(r->result, level->owner, i, &ci, &unused, &work);
    if (status == LITRYN_OK)
    {
        status = format_child(r->result, level->owner, j, &cj, &unused, &work);
    }
    /* Each end's Text, or the inline scopes around it in its child of the flow. */
    flow_path left, right;
    bool left_found = false, right_found = false;
    if (status == LITRYN_OK)
    {
        status = flow_chain(r, ci, a.start, r->target, &left, &left_found, &work);
    }
    if (status == LITRYN_OK)
    {
        status = flow_chain(r, cj, b.start, last_text, &right, &right_found, &work);
    }
    if (status != LITRYN_OK || !left_found || !right_found)
    {
        return status; /* Other structure around an end: the format range's. */
    }
    /* Between the ends only separators and what may be deleted whole (flow_clean). */
    size_t separators = 0;
    for (size_t c = i; c <= j; ++c)
    {
        if ((c == i && left.count) || (c == j && right.count))
        {
            continue;
        }
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info info;
        status = format_child(r->result, level->owner, c, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
        }
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR && !info.flags && !info.issue_count)
        {
            ++separators;
            continue;
        }
        bool clean;
        status = flow_clean(r, child, FLOW_LEVELS, &clean, &work);
        if (status != LITRYN_OK || !clean)
        {
            return status;
        }
    }
    if (!separators && (left.count || right.count))
    {
        return LITRYN_OK; /* One paragraph's scopes: the format range's. */
    }
    if (left.count || right.count)
    {
        /* An end inside inline scopes of its flow child: each side keeps its scopes' remaining
         * text, or the deletion reaches past a scope it empties to the plain flow below. */
        bool cut_start = false, cut_end = false, handled = false;
        status = flow_cut(r, r->target, from, &cut_start, &work);
        if (status == LITRYN_OK)
        {
            status = flow_cut(r, last_text, to, &cut_end, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out_applies = true;
        if (!cut_start || !cut_end)
        {
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work,
                                           out_plan, out_disposition, out_capability,
                                           out_measurement);
        }
        status =
            flow_remove_nested(allocator, r, &path, k, &left, &right, &from, &to, &handled, scope,
                               work, out_plan, out_disposition, out_capability, out_measurement);
        if (status != LITRYN_OK || handled)
        {
            return status;
        }
        *out_applies = false;
    }
    /* The paragraphs' edges: the separators around the ends, or the scope's braces, past an
     * inline scope's to the paragraph it is in. */
    bool whole_start = false, whole_end = false, separated_start = false, separated_end = false;
    bool cut_start = false, cut_end = false;
    status = flow_bound_blank(r, &path, k, from, true, &whole_start, &separated_start, &work);
    if (status == LITRYN_OK)
    {
        status = flow_bound_blank(r, &path, k, to, false, &whole_end, &separated_end, &work);
    }
    if (status == LITRYN_OK)
    {
        status = flow_cut(r, r->target, r->selection.start, &cut_start, &work);
    }
    if (status == LITRYN_OK)
    {
        status = flow_cut(r, last_text, r->selection.start + r->selection.length, &cut_end, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool whole = whole_start && whole_end;
    if (!separators && (r->replacement_length || !whole || (!separated_start && !separated_end)))
    {
        return LITRYN_OK; /* Inside one paragraph, or its only one: the format range's. */
    }
    *out_applies = true;
    if (from < level->start || to > level->end || !cut_start || !cut_end)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    return flow_remove(allocator, r, &path, k, from, to, whole, false, SIZE_MAX, scope, work,
                       out_plan, out_disposition, out_capability, out_measurement);
}

/* Whether `node` is an inline object (LANGUAGE §5): a complete anchored visual whose `anchor`
 * does not set it on lines of its own, as lowering and the windowed profile read it, a margin note
 * or a construct its publication realized as one (a note in its line, a figure's or a group's, an
 * artwork's use), or inline maths (§12). */
static litryn_result anchored_inline(const litryn_authored_text_edit_request *r,
                                     litryn_authored_handle node, bool *out,
                                     litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_authored_construct_info construct;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_MATH && !info.flags &&
        !info.issue_count)
    {
        *out = true; /* Inline maths (LANGUAGE §12): one object of its line. */
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags ||
        info.issue_count)
    {
        return status;
    }
    status = litryn_authored_result_construct(r->result, node, &construct);
    ++work->authored_records_inspected;
    if (status == LITRYN_OK && construct.complete &&
        (construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
         construct.core_form == LITRYN_AUTHORED_CORE_REF ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
         construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT))
    {
        /* A field in text (a note's mark, a \\ref, a page number or count): its generated label
         * is one object of its line. */
        *out = true;
        return LITRYN_OK;
    }
    if (status == LITRYN_OK && construct.complete &&
        construct.core_form == LITRYN_AUTHORED_CORE_FIGURE)
    {
        /* A captionless figure in a page margin written in its line, which the publication
         * realized as an object of that line; any other figure stands on lines of its own. */
        *out = litryn_authored_realized_object(r->realized, node);
        return LITRYN_OK;
    }
    if (status != LITRYN_OK || !construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_ANCHORED &&
         (construct.core_form != LITRYN_AUTHORED_CORE_NONE ||
          !litryn_authored_realized_object(r->realized, node))))
    {
        return status;
    }
    bool above = false, margin = false;
    for (size_t e = 0; status == LITRYN_OK && !above && e < info.entry_count; ++e)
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
        if (status == LITRYN_OK && spelled.length == 5)
        {
            status = litryn_authored_result_copy_origin(r->result, &spelled, r->source_id,
                                                        r->source, word);
            work->context_bytes_inspected += 5;
            above = status == LITRYN_OK && !memcmp(word, "above", 5);
        }
        else if (status == LITRYN_OK && (spelled.length == 3 || spelled.length == 4 ||
                                         spelled.length == 6 || spelled.length == 7))
        {
            status = litryn_authored_result_copy_origin(r->result, &spelled, r->source_id,
                                                        r->source, word);
            work->context_bytes_inspected += spelled.length;
            margin = status == LITRYN_OK &&
                     (spelled.length == 7   ? !memcmp(word, "outside", 7)
                      : spelled.length == 6 ? !memcmp(word, "inside", 6)
                                            : spelled.length == 4 && !memcmp(word, "free", 4));
            above = status == LITRYN_OK &&
                    (margin ||
                     (spelled.length == 3 ? !memcmp(word, "top", 3)
                                          : spelled.length == 6 && !memcmp(word, "bottom", 6)));
        }
    }
    /* A margin note or a free object written in its line (`outside`, `inside` or `free` after
     * text in its paragraph) is one the publication realized as an object of its line. */
    *out = status == LITRYN_OK &&
           (!above || (margin && litryn_authored_realized_object(r->realized, node)));
    return status;
}

static litryn_result break_indent(const litryn_authored_text_edit_request *r, size_t at,
                                  size_t *out, litryn_authored_edit_measurement *work);

/* Enter over a range holding an inline object or a note's mark, in a paragraph of a story's or a
 * block's flow: the range goes and a blank line (the paragraph's line indent after it) stands
 * where it was. At the paragraph's start an empty paragraph precedes the rest, which keeps the
 * caret; at its end one follows and takes it. Spaces the rest starts with stay as written. */
static litryn_result
anchored_break(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
               litryn_authored_content_scope scope, size_t from, size_t to, size_t interior_start,
               size_t interior_end, litryn_authored_edit_capability capability,
               litryn_authored_edit_line_ending ending, litryn_authored_edit_measurement work,
               litryn_authored_text_edit_plan **out_plan,
               litryn_authored_edit_disposition *out_disposition,
               litryn_authored_edit_capability *out_capability,
               litryn_authored_edit_measurement *out_measurement)
{
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_single_line_ending_bytes(ending, &separator, &separator_length);
    static const unsigned char blank[] = "\\blankline{}";
    unsigned char payload[2 * 2 + 256 + sizeof(blank) + 8]; /* 256: break_indent's BREAK_HEADER. */
    size_t used = 0, indent = interior_start;
    litryn_result status = LITRYN_OK;
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = break_indent(r, interior_start, &indent, &work);
    }
    const bool at_start = from <= interior_start, at_end = to >= interior_end;
    unsigned char right = 0;
    if (status == LITRYN_OK && !at_end)
    {
        status = flow_byte(r, to, &right, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t post = 0;
    bool post_blank = false;
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (at_start)
        {
            memcpy(payload + used, blank, sizeof(blank) - 1);
            used += sizeof(blank) - 1;
        }
        /* The blank line, then the paragraph's first line's indent. */
        for (int k = 0; k < 2; ++k)
        {
            memcpy(payload + used, separator, separator_length);
            used += separator_length;
        }
        if (interior_start > indent)
        {
            status = litryn_source_copy(r->source, r->expected_revision, indent,
                                        interior_start - indent, payload + used);
            work.source_bytes_copied += interior_start - indent;
            used += interior_start - indent;
        }
        post = from + used;
        if (at_end)
        {
            memcpy(payload + used, blank, sizeof(blank) - 1);
            used += sizeof(blank) - 1;
            post_blank = true;
        }
        /* Spaces the rest starts with stay as written, showing nothing there: the caret goes
         * past them. */
        for (size_t past = to; status == LITRYN_OK && !at_end && past < interior_end; ++past)
        {
            status = flow_byte(r, past, &right, &work);
            if (status != LITRYN_OK || !flow_space(right))
            {
                break;
            }
            ++post;
        }
    }
    const litryn_authored_plan_edit edit = {from, to - from, payload, used};
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, post, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
        out_measurement);
    if (status == LITRYN_OK && *out_plan && post_blank)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    return status;
}

static litryn_result
container_break(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending,
                litryn_authored_handle anchored, litryn_authored_edit_measurement seed,
                bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                litryn_authored_edit_disposition *out_disposition,
                litryn_authored_edit_capability *out_capability,
                litryn_authored_edit_measurement *out_measurement);

/* The anchored planner's deletion, or with `enter` its paragraph break (`ending` the document's
 * line ending): the range goes and the paragraph breaks where it stood. */
static litryn_result anchored_plan(litryn_allocator allocator,
                                   const litryn_authored_text_edit_request *r,
                                   litryn_authored_content_scope scope, bool enter,
                                   litryn_authored_edit_line_ending ending, bool *out_applies,
                                   litryn_authored_text_edit_plan **out_plan,
                                   litryn_authored_edit_disposition *out_disposition,
                                   litryn_authored_edit_capability *out_capability,
                                   litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scope.records || !scope.bytes || r->expected_length > scope.bytes ||
        r->selection.start > r->expected_length ||
        r->selection.length > r->expected_length - r->selection.start)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    size_t from = r->selection.start, to = from + r->selection.length;
    /* Down from the scope through its Paragraph, \block and \format bodies and native scopes to
     * the Content whose children hold the range's ends apart, or the one object it is. */
    litryn_authored_handle owner = scope.content, ci, cj;
    size_t i = 0, j = 0;
    bool plain = true;
    for (size_t depth = 0;; ++depth)
    {
        if (depth == 64)
        {
            return LITRYN_OK;
        }
        status = flow_child(r->result, owner, from, &ci, &i, &work);
        if (status == LITRYN_OK)
        {
            status = flow_child(r->result, owner, to - 1, &cj, &j, &work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(ci) ||
            !litryn_authored_handle_is_valid(cj))
        {
            return status;
        }
        if (!litryn_authored_handle_equal(ci, cj))
        {
            break;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, ci, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            owner = ci;
            continue;
        }
        if (enter &&
            (info.kind == LITRYN_AUTHORED_STRONG || info.kind == LITRYN_AUTHORED_EMPHASIS ||
             info.kind == LITRYN_AUTHORED_STRIKE || info.kind == LITRYN_AUTHORED_UNDERLINE))
        {
            /* A fixed scope's text: a heading's or an item's rule closes and reopens it; a
             * paragraph is not broken inside one. */
            plain = false;
            owner = ci;
            continue;
        }
        if (info.kind == LITRYN_AUTHORED_MATH)
        {
            break; /* Inline maths itself: the range must be all of it. */
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            return LITRYN_OK; /* Within one Text: no object in it. */
        }
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, ci, &construct);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED ||
            ((construct.core_form == LITRYN_AUTHORED_CORE_NONE ||
              construct.core_form == LITRYN_AUTHORED_CORE_FIGURE) &&
             litryn_authored_realized_object(r->realized, ci)) ||
            (construct.complete && (construct.core_form == LITRYN_AUTHORED_CORE_NOTE ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_REF ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT)))
        {
            break; /* The object (or field) itself: the range must be all of it. */
        }
        if (!construct.complete || (construct.core_form != LITRYN_AUTHORED_CORE_BLOCK &&
                                    construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
                                    !litryn_authored_core_scope(construct.core_form)))
        {
            return LITRYN_OK;
        }
        /* Enter breaks a paragraph of a story's or a block's flow only: a heading's, an item's or
         * another call's text has its own rule. */
        plain = plain && construct.core_form == LITRYN_AUTHORED_CORE_BLOCK;
        litryn_authored_handle body = litryn_authored_handle_null();
        for (size_t e = 0; e < info.entry_count; ++e)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(r->result, ci, e, &entry);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                body = entry.target;
            }
        }
        if (!litryn_authored_handle_is_valid(body))
        {
            return LITRYN_OK;
        }
        owner = body;
    }
    /* Between the ends: Texts and inline objects, at least one object wholly inside; no
     * ParagraphSeparator (one paragraph); the ends a Text's cut or an object's edge. */
    bool any = false;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    for (size_t k = i; k <= j; ++k)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        status = format_child(r->result, owner, k, &child, &whole, &work);
        if (status != LITRYN_OK || whole.source_entry)
        {
            return status;
        }
        bool object = false;
        status = anchored_inline(r, child, &object, &work);
        if (status == LITRYN_OK && enter && !object)
        {
            /* Enter over a note's whole mark breaks there too: the mark goes with its note, as
             * deleting the range takes it. */
            litryn_authored_node_info held;
            litryn_authored_construct_info construct;
            status = litryn_authored_result_node(r->result, child, &held);
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && held.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                !held.flags && !held.issue_count)
            {
                status = litryn_authored_result_construct(r->result, child, &construct);
                ++work.authored_records_inspected;
                object = status == LITRYN_OK && construct.complete &&
                         construct.core_form == LITRYN_AUTHORED_CORE_NOTE;
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (object)
        {
            const bool inside = whole.start >= from && whole.start + whole.length <= to;
            any |= inside;
            if (!inside)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION; /* Part of one. */
            }
            continue;
        }
        bool clean = false;
        status = flow_text(r->result, child, &clean, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!clean)
        {
            if (!any && k == j)
            {
                return LITRYN_OK;
            }
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            continue;
        }
        bool cut = true;
        if (k == i && from > whole.start)
        {
            status = flow_cut(r, child, from, &cut, &work);
        }
        if (status == LITRYN_OK && cut && k == j && to < whole.start + whole.length)
        {
            status = flow_cut(r, child, to, &cut, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!cut)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
    }
    if (!any)
    {
        return LITRYN_OK;
    }
    *out_applies = true;
    /* The paragraph's edges: the separators around the ends, or its owner's first and last
     * children's; its edge spaces are not its text (layout suppresses them). */
    litryn_authored_node_info owner_info;
    status = litryn_authored_result_node(r->result, owner, &owner_info);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || !owner_info.child_count)
    {
        return status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : status;
    }
    size_t interior_start = SIZE_MAX, interior_end = SIZE_MAX;
    bool neighbour = false;
    for (size_t k = i + 1; status == LITRYN_OK && interior_start == SIZE_MAX && k-- > 0;)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info info;
        status = format_child(r->result, owner, k, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
        }
        ++work.authored_records_inspected;
        if (status == LITRYN_OK && k < i &&
            (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
             info.kind == LITRYN_AUTHORED_PARAGRAPH))
        {
            interior_start = whole.start + whole.length; /* A separator, or a root paragraph. */
            neighbour = true;
        }
        else if (status == LITRYN_OK && !k)
        {
            interior_start = whole.start;
        }
    }
    for (size_t k = j;
         status == LITRYN_OK && interior_end == SIZE_MAX && k < owner_info.child_count; ++k)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info info;
        status = format_child(r->result, owner, k, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
        }
        ++work.authored_records_inspected;
        if (status == LITRYN_OK && k > j &&
            (info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
             info.kind == LITRYN_AUTHORED_PARAGRAPH))
        {
            interior_end = whole.start;
            neighbour = true;
        }
        else if (status == LITRYN_OK && k + 1 == owner_info.child_count)
        {
            interior_end = whole.start + whole.length;
        }
    }
    for (unsigned char byte = ' ';
         status == LITRYN_OK && interior_start < from && flow_space(byte);)
    {
        status = flow_byte(r, interior_start, &byte, &work);
        interior_start += status == LITRYN_OK && flow_space(byte);
    }
    for (unsigned char byte = ' '; status == LITRYN_OK && interior_end > to && flow_space(byte);)
    {
        status = flow_byte(r, interior_end - 1, &byte, &work);
        interior_end -= status == LITRYN_OK && flow_space(byte);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* All of its paragraph: an empty paragraph stays, `\blankline{}`, as the flow planner leaves
     * one; never the story's only text. */
    const bool whole = from <= interior_start && to >= interior_end;
    unsigned char left = 0, right = 0;
    if (enter && !plain && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* In a heading's or an item's own text: the range goes and that text's rule breaks it
         * where the range stood (EDITING "Enter in a heading or a list item"). */
        bool split = false;
        status = container_break(allocator, r, scope, ending, owner, work, &split, out_plan,
                                 out_disposition, out_capability, out_measurement);
        if (status != LITRYN_OK || split)
        {
            *out_applies = status == LITRYN_OK;
            return status;
        }
    }
    if (enter)
    {
        *out_applies = true;
        return anchored_break(
            allocator, r, scope, from, to, interior_start, interior_end,
            plain && !whole ? capability : LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
            ending, work, out_plan, out_disposition, out_capability, out_measurement);
    }
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE && whole && !neighbour)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE && !whole)
    {
        if (from > interior_start)
        {
            status = flow_byte(r, from - 1, &left, &work);
        }
        if (status == LITRYN_OK && to < interior_end)
        {
            status = flow_byte(r, to, &right, &work);
        }
        const bool left_edge = from <= interior_start, right_edge = to >= interior_end;
        if (status == LITRYN_OK && flow_space(right) && (left_edge || flow_space(left)))
        {
            ++to; /* The space after goes with it: one space survives, none at an edge. */
            right = 0;
            if (to < interior_end)
            {
                status = flow_byte(r, to, &right, &work);
            }
        }
        else if (status == LITRYN_OK && flow_space(left) && right_edge)
        {
            --from; /* At the paragraph's end, the space before goes with it. */
            left = 0;
            if (from > interior_start)
            {
                status = flow_byte(r, from - 1, &left, &work);
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if ((flow_space(right) && (from <= interior_start || flow_space(left))) ||
            (flow_space(left) && to >= interior_end) ||
            (right >= 0x80 && from > interior_start && !flow_space(left)) ||
            (left == '-' && right == '-'))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    /* A construct alone on its lines holds its line's end; the marker replaces the construct. */
    for (unsigned char byte = ' '; status == LITRYN_OK &&
                                   capability == LITRYN_AUTHORED_EDIT_CAPABLE && whole &&
                                   to > from + 1 && flow_space(byte);)
    {
        status = flow_byte(r, to - 1, &byte, &work);
        to -= status == LITRYN_OK && flow_space(byte);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    static const unsigned char blank[] = "\\blankline{}";
    litryn_authored_plan_edit edit = {.start = from,
                                      .delete_length = to - from,
                                      .insert = whole ? blank : NULL,
                                      .insert_length = whole ? sizeof(blank) - 1 : 0};
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.text_fragments_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    const litryn_authored_edit_affinity affinity =
        whole || from <= interior_start || flow_space(left) ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                            : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, from, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (status == LITRYN_OK && plan && whole)
    {
        litryn_authored_plan_draft_get(plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_anchored_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return anchored_plan(allocator, r, scope, false, LITRYN_AUTHORED_EDIT_LINE_LF, out_applies,
                         out_plan, out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_anchored_break_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return anchored_plan(allocator, r, scope, true, ending, out_applies, out_plan, out_disposition,
                         out_capability, out_measurement);
}

litryn_result litryn_authored_anchored_type_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *r,
                                                 litryn_authored_content_scope scope,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_plan || !out_disposition ||
        !out_capability || r->selection.length || !r->replacement_length || !r->replacement)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!scope.records || !scope.bytes || r->expected_length > scope.bytes ||
        r->selection.start > r->expected_length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    /* The object itself, whole in this Source, the caret at one of its ends. */
    bool object = false;
    litryn_authored_origin whole = {0};
    status = anchored_inline(r, r->target, &object, &work);
    if (status == LITRYN_OK && object)
    {
        status = litryn_edit_node_whole(r->result, r->target, &whole);
        ++work.authored_records_inspected;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t at = r->selection.start;
    const bool after = at == whole.start + whole.length;
    bool horizontal = false;
    if (!object || whole.source_entry || (at != whole.start && !after))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
    }
    else if (!litryn_edit_replacement_valid(r->replacement, r->replacement_length, &horizontal))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    /* Encoded as typing writes it: a space beside the object is an ordinary one, a space on the
     * other side (perhaps the paragraph's edge, which layout suppresses) explicit; `\\|` in a
     * row's body. */
    const unsigned char *typed = r->replacement;
    unsigned char local[256];
    unsigned char *encoded = local;
    size_t capacity = 0, used = 0;
    bool pipe = false;
    status = litryn_edit_pipe(r->syntax, at, typed, r->replacement_length, &pipe, &work);
    if (status == LITRYN_OK &&
        !litryn_edit_encode_literal(NULL, &capacity, typed, r->replacement_length, !after, after,
                                    pipe))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status == LITRYN_OK && capacity > sizeof(local))
    {
        status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&encoded, &work);
        if (status != LITRYN_OK)
        {
            encoded = local;
        }
    }
    if (status == LITRYN_OK)
    {
        (void)litryn_edit_encode_literal(encoded, &used, typed, r->replacement_length, !after,
                                         after, pipe);
        work.replacement_bytes_inspected = r->replacement_length;
        /* Text that would continue the construct's name after it (`\\page-number` and `X`)
         * follows an empty body, `{}`, which ends the name (LANGUAGE §12 "Tokens"). */
        bool terminate = false;
        litryn_authored_plan_edit edit = {
            .start = at, .delete_length = 0, .insert = encoded, .insert_length = used};
        status = litryn_edit_command_join(r->source, r->syntax, &edit, 1, 0, &terminate, &work,
                                          &capability);
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && terminate)
        {
            unsigned char *grown = NULL;
            status = litryn_edit_allocate_counted(allocator, used + 2, 1, (void **)&grown, &work);
            if (status == LITRYN_OK)
            {
                memcpy(grown, "{}", 2);
                memcpy(grown + 2, encoded, used);
                if (encoded != local)
                {
                    litryn_deallocate(allocator, encoded, capacity, 1);
                }
                encoded = grown;
                capacity = used += 2;
                edit.insert = encoded;
                edit.insert_length = used;
            }
        }
        /* Nothing the typed text spells may join the source beside it: a body or literal
         * opener after the construct, or a comment opened at a line's start. The name's end was
         * checked above: an empty body after it is that end, not an input. */
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && !terminate)
        {
            status =
                litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
        }
        else if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            bool shield = false;
            status = litryn_edit_comment_join(r->source, r->syntax, &edit, 1, 0, &shield, &work,
                                              &capability);
            if (status == LITRYN_OK && shield)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            }
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (work.authored_records_inspected > scope.records ||
         work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* The caret after the typed text, in the Text it now is. */
        status = litryn_authored_plan_single(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            at, at, encoded, used, used, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan,
            out_disposition, out_capability, out_measurement);
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                         out_capability, out_measurement);
    }
    if (encoded != local)
    {
        litryn_deallocate(allocator, encoded, capacity, 1);
    }
    return status;
}

litryn_result litryn_authored_anchored_edge(const litryn_authored_text_edit_request *r,
                                            litryn_authored_content_scope scope, bool *out_applies,
                                            size_t *out_position,
                                            litryn_authored_edit_measurement *work)
{
    if (!r || !out_applies || !out_position || !work || r->selection.length ||
        r->replacement_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_result status = litryn_authored_edit_validate_state(
        r->source, r->syntax, r->result, r->source_id, r->expected_revision, r->expected_length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool object = false;
    litryn_authored_origin whole = {0};
    status = anchored_inline(r, r->target, &object, work);
    if (status == LITRYN_OK && object)
    {
        status = litryn_edit_node_whole(r->result, r->target, &whole);
        ++work->authored_records_inspected;
    }
    const size_t at = r->selection.start;
    if (status != LITRYN_OK || !object || whole.source_entry ||
        (at != whole.start && at != whole.start + whole.length))
    {
        return status;
    }
    const bool after = at == whole.start + whole.length;
    /* The paragraph of the scope's Content holding the construct as its first or last child. */
    litryn_authored_node_info content;
    status = litryn_authored_result_node(r->result, scope.content, &content);
    ++work->authored_records_inspected;
    litryn_authored_origin paragraph = {0};
    bool edge = false;
    for (size_t i = 0; status == LITRYN_OK && !paragraph.length && i < content.child_count; ++i)
    {
        if (work->authored_records_inspected >= scope.records)
        {
            return LITRYN_ERROR_LIMIT;
        }
        litryn_authored_handle child;
        litryn_authored_node_info info;
        litryn_authored_origin origin;
        status = litryn_authored_result_child(r->result, scope.content, i, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &origin);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_PARAGRAPH || !info.child_count ||
            origin.source_entry || whole.start < origin.start ||
            whole.start + whole.length > origin.start + origin.length)
        {
            continue;
        }
        paragraph = origin;
        litryn_authored_handle side;
        status =
            litryn_authored_result_child(r->result, child, after ? info.child_count - 1 : 0, &side);
        ++work->authored_records_inspected;
        edge = status == LITRYN_OK && litryn_authored_handle_equal(side, r->target);
    }
    if (status == LITRYN_OK && edge)
    {
        *out_applies = true;
        *out_position = after ? paragraph.start + paragraph.length : paragraph.start;
    }
    return status;
}

/* The flow holding `node`: down from its root Paragraph in `scope` through scope bodies to the
 * level of which `node` is a child (*index). *flow false: none such. */
static litryn_result flow_find(const litryn_authored_text_edit_request *r,
                               litryn_authored_content_scope scope, litryn_authored_handle node,
                               size_t start, litryn_authored_handle *out_owner, size_t *out_index,
                               bool *out_flow, litryn_authored_edit_measurement *work)
{
    *out_flow = false;
    flow_path path;
    size_t unused = 0;
    bool found = false;
    const litryn_result status =
        flow_locate(r, scope, start, start, node, &path, &unused, &found, work);
    if (status == LITRYN_OK && found && path.count > 1)
    {
        *out_owner = path.level[path.count - 1].owner;
        *out_index = path.level[path.count - 1].index;
        *out_flow = true;
    }
    return status;
}

/* Whether child `index` of `owner` is a clean Text of whitespace only (the line end after an
 * inline object ending its paragraph is one). */
static litryn_result flow_blank_child(const litryn_authored_text_edit_request *r,
                                      litryn_authored_handle owner, size_t index, bool *out,
                                      litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_handle child;
    litryn_authored_origin whole;
    bool clean = false;
    litryn_result status = format_child(r->result, owner, index, &child, &whole, work);
    if (status == LITRYN_OK && !whole.source_entry)
    {
        status = flow_text(r->result, child, &clean, work);
    }
    if (status == LITRYN_OK && clean)
    {
        status = flow_blank(r, whole.start, whole.start + whole.length, out, work);
    }
    return status;
}

/* Child `index`'s neighbour of `owner` towards `backward`, if any (*out). */
static bool flow_step(size_t index, bool backward, size_t count, size_t *out)
{
    if (backward ? index == 0 : index + 1 >= count)
    {
        return false;
    }
    *out = backward ? index - 1 : index + 1;
    return true;
}

/* A neighbouring paragraph's visible edge in `owner`'s flow, across the separator beside child
 * `index` (before it when `backward`): *out_edge, with *out_text its Text, an inline object at
 * that edge (*out_object, *out_edge the construct's edge towards the separator), or a clean empty
 * paragraph's marker (*out_marker, *out_edge its far edge). *found false: none of these. Beside
 * an object (child `index` when `near_object`, or the neighbour), the line end after one ending
 * its paragraph is a blank Text of its own between it and the separator. */
static litryn_result flow_neighbour(const litryn_authored_text_edit_request *r,
                                    litryn_authored_handle owner, size_t index, bool backward,
                                    bool near_object, bool *found, bool *out_marker,
                                    bool *out_object, litryn_authored_handle *out_text,
                                    size_t *out_separator, size_t *out_edge,
                                    litryn_authored_edit_measurement *work)
{
    *found = false;
    *out_object = false;
    litryn_authored_node_info owner_info;
    litryn_result status = litryn_authored_result_node(r->result, owner, &owner_info);
    ++work->authored_records_inspected;
    size_t at = 0, beyond = 0;
    if (status != LITRYN_OK || !flow_step(index, backward, owner_info.child_count, &at))
    {
        return status;
    }
    bool blank = false;
    if (near_object)
    {
        status = flow_blank_child(r, owner, at, &blank, work);
        if (status != LITRYN_OK || (blank && !flow_step(at, backward, owner_info.child_count, &at)))
        {
            return status;
        }
    }
    if (!flow_step(at, backward, owner_info.child_count, &beyond))
    {
        return LITRYN_OK;
    }
    litryn_authored_handle separator, neighbour;
    litryn_authored_origin separator_origin, neighbour_origin;
    litryn_authored_node_info separator_info, neighbour_info;
    status = format_child(r->result, owner, at, &separator, &separator_origin, work);
    if (status == LITRYN_OK)
    {
        status = flow_blank_child(r, owner, beyond, &blank, work);
    }
    if (status == LITRYN_OK && blank)
    {
        /* A blank Text with an object beyond it: the object is the neighbour's edge. */
        size_t object_at = 0;
        bool object = false;
        if (flow_step(beyond, backward, owner_info.child_count, &object_at))
        {
            status = format_child(r->result, owner, object_at, &neighbour, &neighbour_origin, work);
            if (status == LITRYN_OK)
            {
                status = anchored_inline(r, neighbour, &object, work);
            }
        }
        if (status == LITRYN_OK && object)
        {
            beyond = object_at;
        }
    }
    if (status == LITRYN_OK)
    {
        status = format_child(r->result, owner, beyond, &neighbour, &neighbour_origin, work);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(r->result, separator, &separator_info);
    }
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(r->result, neighbour, &neighbour_info);
    }
    work->authored_records_inspected += 2;
    if (status != LITRYN_OK || separator_info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
        separator_info.flags || separator_info.issue_count || neighbour_origin.source_entry ||
        separator_origin.source_entry)
    {
        return status;
    }
    /* The separator's edge on the caret's side. */
    *out_separator =
        backward ? separator_origin.start + separator_origin.length : separator_origin.start;
    *out_text = neighbour;
    bool object = false;
    status = anchored_inline(r, neighbour, &object, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (object)
    {
        /* An inline object (a field, a picture, inline maths) at the neighbour's edge: one atom
         * of its flow, the join's seam at the construct's edge (EDITING "Stops");
         * whitespace between it and the separator is a Text of its own, not this. */
        *out_marker = false;
        *out_object = true;
        *out_edge =
            backward ? neighbour_origin.start + neighbour_origin.length : neighbour_origin.start;
        *found = true;
        return LITRYN_OK;
    }
    if (neighbour_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, neighbour, &construct);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE ||
            !construct.complete || neighbour_info.flags || neighbour_info.issue_count ||
            neighbour_info.child_count || neighbour_info.entry_count)
        {
            return status;
        }
        *out_marker = true;
        *out_edge =
            backward ? neighbour_origin.start : neighbour_origin.start + neighbour_origin.length;
        *found = true;
        return LITRYN_OK;
    }
    bool clean;
    status = flow_text(r->result, neighbour, &clean, work);
    if (status != LITRYN_OK || !clean)
    {
        return status;
    }
    size_t edge =
        backward ? separator_origin.start : separator_origin.start + separator_origin.length;
    for (;;)
    {
        unsigned char byte = 0;
        if (backward ? edge <= neighbour_origin.start
                     : edge >= neighbour_origin.start + neighbour_origin.length)
        {
            return LITRYN_OK;
        }
        status = flow_byte(r, backward ? edge - 1 : edge, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
        edge = backward ? edge - 1 : edge + 1;
    }
    *out_marker = false;
    *out_edge = edge;
    *found = true;
    return LITRYN_OK;
}

/* One deletion [from, to) with a TEXT post caret at `from`. */
static litryn_result flow_plain_plan(litryn_allocator allocator,
                                     const litryn_authored_text_edit_request *r, size_t from,
                                     size_t to, litryn_authored_edit_affinity affinity,
                                     litryn_authored_edit_measurement work,
                                     litryn_authored_text_edit_plan **out_plan,
                                     litryn_authored_edit_disposition *out_disposition,
                                     litryn_authored_edit_capability *out_capability,
                                     litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_plan_edit edit = {.start = from, .delete_length = to - from};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_result status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, from, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* Whether the inline scopes `far` (a node of the level above) and `near` (a path level) pair for a
 * join: fixed wrappers of one kind, or spans whose headers are the same bytes (Enter copies a
 * span's header to split it, LANGUAGE §12). *far_body is `far`'s body. */
static litryn_result flow_same_scope(const litryn_authored_text_edit_request *r,
                                     litryn_authored_handle far, const flow_level *near,
                                     litryn_authored_handle *far_body, bool *same,
                                     litryn_authored_edit_measurement *work)
{
    *same = false;
    bool inline_body = false;
    litryn_result status = flow_scope(r->result, far, far_body, &inline_body, work);
    litryn_authored_node_info a, b;
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(*far_body) && inline_body)
    {
        status = litryn_authored_result_node(r->result, far, &a);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, near->owner, &b);
        }
        work->authored_records_inspected += 2;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(*far_body) || !inline_body)
    {
        return status;
    }
    if (a.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        *same = a.kind == b.kind; /* A fixed wrapper is its own body. */
        return LITRYN_OK;
    }
    /* A link pairs with none: links at a seam stay apart, as at the root (join_same_span). */
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(r->result, far, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || construct.core_form == LITRYN_AUTHORED_CORE_LINK)
    {
        return status;
    }
    /* A span: the near level is its body, past its header [whole_start, start). */
    litryn_authored_origin whole;
    status = litryn_edit_node_whole(r->result, far, &whole);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || whole.source_entry || b.kind != LITRYN_AUTHORED_CONTENT)
    {
        return status;
    }
    size_t start = 0, end = 0;
    bool interior = false;
    status = flow_interior(r->result, *far_body, &start, &end, &interior, work);
    if (status != LITRYN_OK || !interior || start < whole.start ||
        start - whole.start != near->start - near->whole_start)
    {
        return status;
    }
    for (size_t k = 0; k < start - whole.start; ++k)
    {
        unsigned char x, y;
        status = flow_byte(r, whole.start + k, &x, work);
        if (status == LITRYN_OK)
        {
            status = flow_byte(r, near->whole_start + k, &y, work);
        }
        if (status != LITRYN_OK || x != y)
        {
            return status;
        }
    }
    *same = true;
    return LITRYN_OK;
}

/* The inline scope `far` across a separator at level `k` from the scope the caret's path left at
 * level k + 1, paired while they match (flow_same_scope), then the far one's child at that edge
 * with level k + 2, and so on, outermost first: *far_edge becomes the innermost paired far scope's
 * interior edge towards the separator, *far_body that scope's body, *near_edge the near one's
 * edge; *paired is false where the first pair does not match. */
static litryn_result flow_pair(const litryn_authored_text_edit_request *r, const flow_path *path,
                               size_t k, litryn_authored_handle far, bool backward,
                               size_t *far_edge, litryn_authored_handle *far_body,
                               size_t *near_edge, bool *paired,
                               litryn_authored_edit_measurement *work)
{
    *paired = false;
    const size_t n = k + 1;
    if (n >= path->count || !path->level[n].inline_scope)
    {
        return LITRYN_OK;
    }
    const flow_level *near = &path->level[n];
    litryn_authored_handle body = litryn_authored_handle_null();
    bool same = false;
    litryn_result status = flow_same_scope(r, far, near, &body, &same, work);
    if (status != LITRYN_OK || !same)
    {
        return status;
    }
    litryn_authored_origin whole;
    size_t start = 0, end = 0;
    bool interior = false;
    status = litryn_edit_node_whole(r->result, far, &whole);
    if (status == LITRYN_OK)
    {
        status = flow_interior(r->result, body, &start, &end, &interior, work);
    }
    if (status != LITRYN_OK || !interior || whole.source_entry ||
        (backward ? whole.start + whole.length != *far_edge : whole.start != *far_edge))
    {
        return status;
    }
    *far_edge = backward ? end : start;
    *far_body = body;
    *near_edge = backward ? near->start : near->end;
    *paired = true;
    /* The far scope's child at that edge pairs with the next near level, if one matches. */
    if (start == end)
    {
        return LITRYN_OK;
    }
    size_t index = 0;
    litryn_authored_handle child;
    status = flow_child(r->result, body, backward ? end - 1 : start, &child, &index, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
    {
        return status;
    }
    size_t far_next = *far_edge, near_next = *near_edge;
    litryn_authored_handle body_next = body;
    bool deeper = false;
    status =
        flow_pair(r, path, n, child, backward, &far_next, &body_next, &near_next, &deeper, work);
    if (status == LITRYN_OK && deeper)
    {
        *far_edge = far_next;
        *far_body = body_next;
        *near_edge = near_next;
    }
    return status;
}

/* Whether `node`, an inline scope (flow_scope) across a separator, keeps its text at the edge
 * towards it (its end, `backward`) as shown once the paragraphs join: neither it nor a scope
 * nested at that edge is empty or holds whitespace there, hidden at its paragraph's edge now.
 * *inner is the innermost such scope's interior edge there. */
static litryn_result flow_scope_shows(const litryn_authored_text_edit_request *r,
                                      litryn_authored_handle node, bool backward, bool *out,
                                      size_t *inner, litryn_authored_edit_measurement *work)
{
    *out = false;
    for (size_t depth = 0; depth < FLOW_LEVELS; ++depth)
    {
        litryn_authored_handle body;
        bool inline_body = false;
        litryn_result status = flow_scope(r->result, node, &body, &inline_body, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!litryn_authored_handle_is_valid(body) || !inline_body)
        {
            *out = depth != 0; /* Past the outermost: its text, the byte already read. */
            return LITRYN_OK;
        }
        size_t start = 0, end = 0;
        bool interior = false;
        unsigned char byte = 0;
        status = flow_interior(r->result, body, &start, &end, &interior, work);
        if (status == LITRYN_OK && interior && start < end)
        {
            status = flow_byte(r, backward ? end - 1 : start, &byte, work);
        }
        if (status != LITRYN_OK || !interior || start == end || flow_space(byte))
        {
            return status;
        }
        *inner = backward ? end : start;
        size_t index = 0;
        status = flow_child(r->result, body, backward ? end - 1 : start, &node, &index, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!litryn_authored_handle_is_valid(node))
        {
            *out = true;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The end of one blank line from `at` towards `limit` (forward, or backward before `at`): two line
 * endings, CR LF one, and the whitespace between, as Enter writes with an empty paragraph's
 * marker; line endings past it stay as written. */
static litryn_result blank_line_cut(const litryn_authored_text_edit_request *r, size_t at,
                                    size_t limit, bool forward, size_t *out,
                                    litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    for (size_t endings = 0; status == LITRYN_OK && endings < 2 && at != limit;)
    {
        unsigned char byte = 0, pair = 0;
        status = flow_byte(r, forward ? at : at - 1, &byte, work);
        at = forward ? at + 1 : at - 1;
        const unsigned char first = forward ? '\r' : '\n';
        if (status == LITRYN_OK && byte == first && at != limit)
        {
            status = flow_byte(r, forward ? at : at - 1, &pair, work);
            if (status == LITRYN_OK && pair == (forward ? '\n' : '\r'))
            {
                at = forward ? at + 1 : at - 1; /* CR LF is one line ending. */
            }
        }
        endings += byte == '\n' || byte == '\r';
    }
    *out = at;
    return status;
}

/* Whether `node` is an empty paragraph's clean marker, `\\blankline{}`: *out_whole its bytes. */
static litryn_result flow_blank_marker(const litryn_authored_result *result,
                                       litryn_authored_handle node, bool *out,
                                       litryn_authored_origin *out_whole,
                                       litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || info.flags ||
        info.issue_count || info.child_count || info.entry_count)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(result, node, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE ||
        !construct.complete)
    {
        return status;
    }
    status = litryn_edit_node_whole(result, node, out_whole);
    *out = status == LITRYN_OK && !out_whole->source_entry;
    return status;
}

/* Backspace at a paragraph's start, or Delete at its end, whose separator is not beside its Text
 * `text` in one flow: it is first or last in a wrapper's body, the paragraph going on outside the
 * wrapper, or inside a wrapper written beside the Text. It is reached out of an inline scope at its
 * edge, or into one beside at its far edge, past blank Text in its own flow alone; the separator
 * and the whitespace around it there go, every delimiter stays. */
static litryn_result flow_join_across(litryn_allocator allocator,
                                      const litryn_authored_text_edit_request *r,
                                      litryn_authored_content_scope scope, flow_path *path,
                                      bool backward, litryn_authored_origin text,
                                      litryn_authored_edit_measurement work, bool *out_applies,
                                      litryn_authored_text_edit_plan **out_plan,
                                      litryn_authored_edit_disposition *out_disposition,
                                      litryn_authored_edit_capability *out_capability,
                                      litryn_authored_edit_measurement *out_measurement)
{
    const size_t caret = r->selection.start;
    size_t k = path->count - 1;
    size_t slot = backward ? path->level[k].index : path->level[k].index + 1;
    size_t kept = SIZE_MAX, inner = 0;
    /* Blank Text passed outside the separator's flow would be left, its hidden space shown. */
    bool moved = false, found = false, skipped = false;
    size_t skipped_level = SIZE_MAX; /* Where blank Text was passed, if at one level only. */
    litryn_authored_origin separator = {0};
    litryn_result status = LITRYN_OK;
    for (size_t step = 0; !found && step < 4 * FLOW_LEVELS; ++step)
    {
        flow_level *level = &path->level[k];
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, level->owner, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (backward ? slot == 0 : slot >= info.child_count)
        {
            if (!level->inline_scope || !k || skipped)
            {
                return LITRYN_OK;
            }
            --k;
            slot = backward ? path->level[k].index : path->level[k].index + 1;
            moved = true;
            continue;
        }
        const size_t c = backward ? slot - 1 : slot;
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info kind;
        status = format_child(r->result, level->owner, c, &child, &whole, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &kind);
            ++work.authored_records_inspected;
        }
        if (status != LITRYN_OK || whole.source_entry)
        {
            return status;
        }
        if (kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            if (kind.flags || kind.issue_count)
            {
                return LITRYN_OK;
            }
            separator = whole;
            found = true;
            break;
        }
        if (kind.kind == LITRYN_AUTHORED_TEXT)
        {
            bool clean = false, blank = false;
            status = flow_text(r->result, child, &clean, &work);
            if (status == LITRYN_OK && clean)
            {
                status = flow_blank(r, whole.start, whole.start + whole.length, &blank, &work);
            }
            if (status != LITRYN_OK || !blank)
            {
                return status; /* Text there: no paragraph edge. */
            }
            slot = backward ? slot - 1 : slot + 1;
            skipped_level = skipped && skipped_level != k ? SIZE_MAX - 1 : k;
            moved = skipped = true;
            continue;
        }
        flow_level next = {.owner = litryn_authored_handle_null(),
                           .whole_start = whole.start,
                           .whole_end = whole.start + whole.length};
        bool interior = false;
        status = flow_scope(r->result, child, &next.owner, &next.inline_scope, &work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(next.owner) &&
            next.inline_scope && k + 1 < FLOW_LEVELS)
        {
            status = flow_interior(r->result, next.owner, &next.start, &next.end, &interior, &work);
        }
        litryn_authored_node_info body;
        if (status == LITRYN_OK && interior)
        {
            status = litryn_authored_result_node(r->result, next.owner, &body);
            ++work.authored_records_inspected;
        }
        if (status != LITRYN_OK || !interior || skipped)
        {
            return status;
        }
        level->index = c;
        path->level[++k] = next;
        path->count = k + 1;
        slot = backward ? body.child_count : 0;
        moved = true;
    }
    if (!found)
    {
        return status;
    }
    const flow_level *level = &path->level[k];
    /* The far side: whitespace, then the neighbouring paragraph's Text in this flow. The flow is a
     * body of paragraphs, never an inline scope's (a clean separator lies in none): at its edge
     * there is no neighbouring paragraph. */
    size_t edge = backward ? separator.start : separator.start + separator.length;
    while (backward ? edge > level->start : edge < level->end)
    {
        unsigned char byte;
        status = flow_byte(r, backward ? edge - 1 : edge, &byte, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
        edge = backward ? edge - 1 : edge + 1;
    }
    if (backward ? edge == level->start : edge == level->end)
    {
        return LITRYN_OK;
    }
    litryn_authored_handle far;
    size_t index = 0;
    bool clean = false;
    status = flow_child(r->result, level->owner, backward ? edge - 1 : edge, &far, &index, &work);
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(far))
    {
        status = flow_text(r->result, far, &clean, &work);
    }
    /* An empty paragraph there: its marker and the blank line between go (EDITING "Joins"). */
    bool marker = false;
    litryn_authored_origin marked = {0};
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far))
    {
        status = flow_blank_marker(r->result, far, &marker, &marked, &work);
        clean = marker;
    }
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far) && moved &&
        (!skipped || skipped_level == k) &&
        caret == (backward ? text.start : text.start + text.length))
    {
        /* Fixed wrappers of one kind, or spans of one header, on both sides of the
         * separator, as Enter splits one (LANGUAGE §12): the join removes the far one's
         * closing and the near one's opening too, so they become one, and the blank Text in
         * the separator's own flow between them goes with it. */
        size_t far_edge = edge, near_edge = 0;
        litryn_authored_handle body = litryn_authored_handle_null();
        bool paired = false;
        status = flow_pair(r, path, k, far, backward, &far_edge, &body, &near_edge, &paired, &work);
        /* Inside the innermost pair, a scope there of another kind stays apart; its text at
         * the edge must show, the caret at the earlier paragraph's text. */
        litryn_authored_handle child = litryn_authored_handle_null();
        size_t at_child = 0;
        if (status == LITRYN_OK && paired)
        {
            status = flow_child(r->result, body, backward ? far_edge - 1 : far_edge, &child,
                                &at_child, &work);
        }
        bool apart = false;
        if (status == LITRYN_OK && paired && litryn_authored_handle_is_valid(child))
        {
            litryn_authored_handle unused;
            status = flow_scope(r->result, child, &unused, &apart, &work);
            apart = apart && litryn_authored_handle_is_valid(unused);
        }
        if (status == LITRYN_OK && apart)
        {
            bool shows = false;
            status = flow_scope_shows(r, child, backward, &shows, &inner, &work);
            if (status != LITRYN_OK || !shows)
            {
                return status;
            }
            kept = backward ? inner : caret;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (paired)
        {
            *out_applies = true;
            return flow_remove(allocator, r, path, k, backward ? far_edge : near_edge,
                               backward ? near_edge : far_edge, false, true, kept, scope, work,
                               out_plan, out_disposition, out_capability, out_measurement);
        }
    }
    if (status == LITRYN_OK && !clean && litryn_authored_handle_is_valid(far))
    {
        /* An inline scope of another kind, or a span of another header, stays apart, as at
         * the root (EDITING "Joins"): only the separator and the whitespace beside it go. */
        status = flow_scope_shows(r, far, backward, &clean, &inner, &work);
        /* The caret at the earlier paragraph's text: the far scope's (Backspace), else the
         * caret's own (Delete), never between the two constructs. */
        kept = backward ? inner : caret;
    }
    if (status != LITRYN_OK || !clean)
    {
        return status;
    }
    /* The near side: whitespace up to the caret in its own flow, else up to the scope's edge,
     * nothing but delimiters lying between that and the caret. */
    size_t near = backward ? separator.start + separator.length : separator.start;
    bool blank = false;
    if (!moved)
    {
        status = backward ? flow_blank(r, near, caret, &blank, &work)
                          : flow_blank(r, caret, near, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        near = caret;
    }
    else
    {
        while (backward ? near < level->end : near > level->start)
        {
            unsigned char byte;
            status = flow_byte(r, backward ? near : near - 1, &byte, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!flow_space(byte))
            {
                break;
            }
            near = backward ? near + 1 : near - 1;
        }
        if (caret != (backward ? text.start : text.start + text.length))
        {
            return LITRYN_OK; /* Whitespace hidden at the Text's edge would show. */
        }
    }
    if (marker)
    {
        /* The marker and one blank line towards the caret, as Enter wrote them. */
        size_t cut = 0;
        status = blank_line_cut(r, backward ? marked.start + marked.length : marked.start, near,
                                backward, &cut, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *out_applies = true;
        return backward ? flow_plain_plan(allocator, r, marked.start, cut,
                                          LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan,
                                          out_disposition, out_capability, out_measurement)
                        : flow_plain_plan(allocator, r, cut, marked.start + marked.length,
                                          LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan,
                                          out_disposition, out_capability, out_measurement);
    }
    /* A line ending past the blank line, between the two texts and nothing else, is a space
     * written as one, as Enter beside one leaves it: the last stays (EDITING "Joins"). */
    size_t from = backward ? edge : near, to = backward ? near : edge;
    size_t endings = 0, last = to;
    unsigned char beside[2] = {' ', ' '};
    status = flow_byte(r, from - 1, &beside[0], &work);
    if (status == LITRYN_OK)
    {
        status = flow_byte(r, to, &beside[1], &work);
    }
    for (size_t at = from;
         status == LITRYN_OK && !flow_space(beside[0]) && !flow_space(beside[1]) && at < to; ++at)
    {
        unsigned char byte;
        status = flow_byte(r, at, &byte, &work);
        if (status != LITRYN_OK || (byte != '\n' && byte != '\r'))
        {
            endings = 0;
            break;
        }
        unsigned char next = 0;
        if (byte == '\r' && at + 1 < to)
        {
            status = flow_byte(r, at + 1, &next, &work);
        }
        last = at;
        at += next == '\n';
        ++endings;
    }
    /* The spaces and tabs written at the seam's edge stay as Enter left them, the left run, else
     * the right (EDITING "Joins"): Backspace's caret goes after them, Delete's stays before. */
    size_t left_run = 0, right_run = 0;
    for (unsigned char byte = ' '; status == LITRYN_OK && !endings && from + left_run < to;
         ++left_run)
    {
        status = flow_byte(r, from + left_run, &byte, &work);
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
    }
    for (unsigned char byte = ' ';
         status == LITRYN_OK && !endings && !left_run && to - right_run > from; ++right_run)
    {
        status = flow_byte(r, to - right_run - 1, &byte, &work);
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    if ((left_run || right_run) && from + left_run + right_run < to)
    {
        const size_t caret_after = left_run ? SIZE_MAX : from + right_run;
        return flow_remove(allocator, r, path, k, from + left_run, to - right_run, false, false,
                           backward ? caret_after : from, scope, work, out_plan, out_disposition,
                           out_capability, out_measurement);
    }
    return flow_remove(allocator, r, path, k, from, endings > 2 ? last : to, false, endings <= 2,
                       kept, scope, work, out_plan, out_disposition, out_capability,
                       out_measurement);
}

/* A join whose seam has an inline object on a side: [from, to), the separator and the whitespace
 * around it, goes; a bare name the joined text would continue (`\\page-number` then `Next`) ends
 * with an empty body `{}` (LANGUAGE §12 "Tokens"), as at the root (edge_join). The caret is at the
 * seam, after that body, with `affinity`. */
static litryn_result flow_seam_plan(litryn_allocator allocator,
                                    const litryn_authored_text_edit_request *r, size_t from,
                                    size_t to, litryn_authored_edit_affinity affinity,
                                    litryn_authored_content_scope scope,
                                    litryn_authored_edit_measurement work,
                                    litryn_authored_text_edit_plan **out_plan,
                                    litryn_authored_edit_disposition *out_disposition,
                                    litryn_authored_edit_capability *out_capability,
                                    litryn_authored_edit_measurement *out_measurement)
{
    static const unsigned char body[] = "{}";
    litryn_authored_plan_edit edit = {.start = from, .delete_length = to - from};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    bool terminate = false;
    litryn_result status =
        litryn_edit_command_join(r->source, r->syntax, &edit, 1, 0, &terminate, &work, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && terminate)
    {
        edit.insert = body;
        edit.insert_length = sizeof(body) - 1;
        bool shield = false;
        status = litryn_edit_comment_join(r->source, r->syntax, &edit, 1, 0, &shield, &work,
                                          &capability);
        if (status == LITRYN_OK && shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status =
            terminate
                ? litryn_edit_join_delimiter_check(r->source, &edit, 1, &work, &capability)
                : litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, from + edit.insert_length, 0, affinity, affinity,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition,
        &capability, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* Moves *at over the spaces and tabs from it towards `limit` (forward, or backward before it). */
static litryn_result seam_run(const litryn_authored_text_edit_request *r, size_t *at, size_t limit,
                              bool forward, litryn_authored_edit_measurement *work)
{
    while (forward ? *at < limit : *at > limit)
    {
        unsigned char byte;
        const litryn_result status =
            litryn_source_copy(r->source, r->expected_revision, forward ? *at : *at - 1, 1, &byte);
        ++work->source_bytes_copied;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        *at = forward ? *at + 1 : *at - 1;
    }
    return LITRYN_OK;
}

/* Backspace at a block paragraph's start, or Delete at its end: the paragraph joins its
 * neighbour across their blank line, or the empty paragraph (`\blankline{}`) there goes. The
 * caret's side is a Text at its visible edge or an inline object (`r->target`) at its edge
 * there; either side may be an inline object, whose construct's edge is the seam. */
litryn_result litryn_authored_flow_join_plan(litryn_allocator allocator,
                                             const litryn_authored_text_edit_request *r,
                                             litryn_authored_content_scope scope, bool backward,
                                             bool *out_applies,
                                             litryn_authored_text_edit_plan **out_plan,
                                             litryn_authored_edit_disposition *out_disposition,
                                             litryn_authored_edit_capability *out_capability,
                                             litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry)
    {
        return status;
    }
    /* The caret beside an inline object: at the construct's edge towards the separator. */
    bool near_object = false;
    status = anchored_inline(r, r->target, &near_object, &work);
    const size_t caret = r->selection.start;
    if (status != LITRYN_OK || (near_object && caret != (backward ? a.start : a.start + a.length)))
    {
        return status;
    }
    flow_path path;
    size_t unused = 0;
    bool located = false;
    status = flow_locate(r, scope, a.start, a.start, r->target, &path, &unused, &located, &work);
    if (status != LITRYN_OK || !located)
    {
        return status;
    }
    bool found = false, marker = false, far_object = false;
    litryn_authored_handle neighbour;
    size_t separator = 0, edge = 0;
    if (path.count > 1)
    {
        const flow_level *level = &path.level[path.count - 1];
        status = flow_neighbour(r, level->owner, level->index, backward, near_object, &found,
                                &marker, &far_object, &neighbour, &separator, &edge, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (!found)
    {
        if (near_object)
        {
            return LITRYN_OK; /* An object inside an inline scope, or beside no separator. */
        }
        return flow_join_across(allocator, r, scope, &path, backward, a, work, out_applies,
                                out_plan, out_disposition, out_capability, out_measurement);
    }
    if (near_object || far_object)
    {
        /* The caret's side ends at the separator (whitespace between), the far side's edge is
         * `edge`: both go; the caret stays at an object's edge it was at (EDITING "Stops"). */
        bool blank;
        status = backward ? flow_blank(r, separator, caret, &blank, &work)
                          : flow_blank(r, caret, separator, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        *out_applies = true;
        if (marker)
        {
            return flow_plain_plan(
                allocator, r, backward ? edge : caret, backward ? caret : edge,
                backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                work, out_plan, out_disposition, out_capability, out_measurement);
        }
        return flow_seam_plan(allocator, r, backward ? edge : caret, backward ? caret : edge,
                              near_object && backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                      : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                              scope, work, out_plan, out_disposition, out_capability,
                              out_measurement);
    }
    if (marker)
    {
        /* The caret at its paragraph's visible edge: the marker and the blank line between go. */
        bool blank;
        status = backward ? flow_blank(r, separator, caret, &blank, &work)
                          : flow_blank(r, caret, separator, &blank, &work);
        if (status != LITRYN_OK || !blank)
        {
            return status;
        }
        *out_applies = true;
        return flow_plain_plan(allocator, r, backward ? edge : caret, backward ? caret : edge,
                               backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                        : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                               work, out_plan, out_disposition, out_capability, out_measurement);
    }
    litryn_authored_text_edit_request join = *r;
    join.target = backward ? neighbour : r->target;
    join.selection = (litryn_authored_edit_selection){
        backward ? edge : caret, backward ? caret - edge : edge - caret,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
    if (!join.selection.length)
    {
        return LITRYN_OK;
    }
    /* The spaces and tabs written at the seam's edge stay as they are, as Enter left them, the
     * left paragraph's when both have some (EDITING "Joins"): the join takes the rest between. */
    const size_t lo = join.selection.start, hi = lo + join.selection.length;
    size_t from = lo, to = hi;
    status = seam_run(r, &from, hi, true, &work);
    if (status == LITRYN_OK && from == lo)
    {
        status = seam_run(r, &to, lo, false, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    join.selection.start = from;
    join.selection.length = to > from ? to - from : 0;
    return litryn_authored_flow_delete_plan(allocator, &join, backward ? r->target : neighbour,
                                            scope, out_applies, out_plan, out_disposition,
                                            out_capability, out_measurement);
}

/* Backspace or Delete on an empty paragraph's marker in a \block's body: the marker and the
 * blank line towards the neighbouring paragraph go, the caret at that paragraph's edge. */
litryn_result litryn_authored_flow_blank_plan(litryn_allocator allocator,
                                              const litryn_authored_text_edit_request *r,
                                              litryn_authored_content_scope scope, bool backward,
                                              bool *out_applies,
                                              litryn_authored_text_edit_plan **out_plan,
                                              litryn_authored_edit_disposition *out_disposition,
                                              litryn_authored_edit_capability *out_capability,
                                              litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin marker;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &marker);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || marker.source_entry)
    {
        return status;
    }
    litryn_authored_handle owner, neighbour;
    size_t index = 0, separator = 0, edge = 0;
    bool flow = false, found = false, blank = false, object = false;
    status = flow_find(r, scope, r->target, marker.start, &owner, &index, &flow, &work);
    if (status == LITRYN_OK && flow)
    {
        /* An object beside: the marker goes up to its edge, as up to a Text's. */
        status = flow_neighbour(r, owner, index, backward, false, &found, &blank, &object,
                                &neighbour, &separator, &edge, &work);
    }
    if (status != LITRYN_OK || !found || blank)
    {
        return status; /* Beside no paragraph, or another marker: the root planner's. */
    }
    /* The marker and one blank line towards the neighbour, as Enter wrote them. */
    size_t cut = 0;
    status = blank_line_cut(r, backward ? marker.start : marker.start + marker.length, edge,
                            !backward, &cut, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    return backward
               ? flow_plain_plan(allocator, r, cut, marker.start + marker.length,
                                 LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan,
                                 out_disposition, out_capability, out_measurement)
               : flow_plain_plan(allocator, r, marker.start, cut, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                 work, out_plan, out_disposition, out_capability, out_measurement);
}

/* A deletion that would empty the text of a heading, a list item, a caption or a table's cell.
 * A heading, an item and a caption are refused (an empty item, heading or caption has no text to
 * keep a caret); a written \cell(…){…} is emptied to `{}`, and a bare cell's text becomes
 * `\cell{}` (an empty bare cell is a generated, read-only no-break space with no caret). */
litryn_result litryn_authored_container_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_handle last_text, litryn_authored_content_scope scope, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !r->selection.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry)
    {
        return status;
    }
    /* Down to the Text, keeping the innermost text container and its body. */
    litryn_authored_handle owner = scope.content, body = litryn_authored_handle_null();
    litryn_authored_core_form container = LITRYN_AUTHORED_CORE_NONE;
    size_t at_index = 0, index = 0;
    for (size_t depth = 0; status == LITRYN_OK && depth < 256; ++depth)
    {
        litryn_authored_handle child;
        status = flow_child(r->result, owner, a.start, &child, &index, &work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
        {
            return status;
        }
        if (litryn_authored_handle_equal(child, r->target))
        {
            at_index = index;
            break;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, child, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            owner = child; /* A Paragraph, or a Strong, Emphasis, Strike or Underline wrapper. */
            continue;
        }
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, child, &construct);
        ++work.authored_records_inspected;
        litryn_authored_handle content = litryn_authored_handle_null();
        for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(r->result, child, e, &entry);
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                content = entry.target;
            }
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(content))
        {
            return status;
        }
        const litryn_authored_core_form core = construct.core_form;
        if (core == LITRYN_AUTHORED_CORE_HEADING || core == LITRYN_AUTHORED_CORE_ITEM ||
            core == LITRYN_AUTHORED_CORE_CAPTION || core == LITRYN_AUTHORED_CORE_CELL ||
            core == LITRYN_AUTHORED_CORE_ROW)
        {
            container = core;
            body = content;
        }
        else if (core == LITRYN_AUTHORED_CORE_BLOCK || core == LITRYN_AUTHORED_CORE_STYLE ||
                 core == LITRYN_AUTHORED_CORE_LINK)
        {
            /* Text within a scope stays the container's text. */
        }
        else if (core == LITRYN_AUTHORED_CORE_LIST || core == LITRYN_AUTHORED_CORE_TABLE ||
                 core == LITRYN_AUTHORED_CORE_FIGURE)
        {
            container = LITRYN_AUTHORED_CORE_NONE;
        }
        else
        {
            return LITRYN_OK; /* A note's body, or other text: its own rules. */
        }
        owner = content;
    }
    if (status != LITRYN_OK || container == LITRYN_AUTHORED_CORE_NONE)
    {
        return status;
    }
    /* The container's text: its body's interior, or a bare cell's between its row's `|`. */
    size_t start, end;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    const litryn_authored_content_scope body_scope = {
        .content = body, .records = scope.records, .bytes = scope.bytes};
    status = litryn_edit_content_interior(r, body_scope, &start, &end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    if (container == LITRYN_AUTHORED_CORE_ROW)
    {
        if (!litryn_authored_handle_equal(owner, body))
        {
            /* The Text sits in a paragraph of the row: find that paragraph's index. */
            litryn_authored_handle child;
            status = flow_child(r->result, body, a.start, &child, &at_index, &work);
            if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
            {
                return status;
            }
        }
        litryn_authored_node_info row;
        status = litryn_authored_result_node(r->result, body, &row);
        ++work.authored_records_inspected;
        for (size_t k = at_index; status == LITRYN_OK && k-- > 0;)
        {
            litryn_authored_handle child;
            litryn_authored_origin whole;
            litryn_authored_node_info info;
            status = format_child(r->result, body, k, &child, &whole, &work);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &info);
            }
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                start = whole.start + whole.length;
                break;
            }
        }
        for (size_t k = at_index + 1; status == LITRYN_OK && k < row.child_count; ++k)
        {
            litryn_authored_handle child;
            litryn_authored_origin whole;
            litryn_authored_node_info info;
            status = format_child(r->result, body, k, &child, &whole, &work);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &info);
            }
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                end = whole.start;
                break;
            }
        }
    }
    const size_t from = r->selection.start, to = from + r->selection.length;
    bool before = false, after = false;
    if (status == LITRYN_OK && from >= start && to <= end)
    {
        status = flow_blank(r, start, from, &before, &work);
    }
    if (status == LITRYN_OK && before)
    {
        status = flow_blank(r, to, end, &after, &work);
    }
    (void)last_text;
    if (status != LITRYN_OK || !before || !after)
    {
        return status; /* Text stays: the ordinary planners'. */
    }
    *out_applies = true;
    if (container == LITRYN_AUTHORED_CORE_ROW)
    {
        /* A bare cell emptied is written `\cell{}`: an empty bare cell is a generated no-break
         * space that takes no caret, an empty written cell's body takes one (LANGUAGE "Tables").
         * Its layout spaces stay; the caret stands in the new braces. */
        static const unsigned char empty[] = "\\cell{}";
        const litryn_authored_plan_edit edit = {.start = from,
                                                .delete_length = to - from,
                                                .insert = empty,
                                                .insert_length = sizeof(empty) - 1};
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            &edit, 1, from, to, from + sizeof(empty) - 2, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
            out_measurement);
    }
    else if (container == LITRYN_AUTHORED_CORE_ITEM)
    {
        /* An item emptied stays an item, `\item{}`, as Word keeps its bullet; its caret line takes
         * the caret. */
        const litryn_authored_plan_edit edit = {start, end - start, NULL, 0};
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            &edit, 1, start, end, start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
            out_measurement);
        if (status == LITRYN_OK && *out_plan)
        {
            litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
                LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        }
    }
    else if (container != LITRYN_AUTHORED_CORE_CELL)
    {
        /* The language has no empty heading or caption (3301). */
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    else
    {
        status = flow_plain_plan(allocator, r, start, end, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work,
                                 out_plan, out_disposition, out_capability, out_measurement);
    }
    /* The emptied cell's caret is its empty body's, a gap: the post-edit caret relocates there. */
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
}

/* Enter in a heading's or a list item's own text (EDITING "Enter in a heading or a list
 * item"). One step of the path from a story's Content down to the edited Text or an empty item's
 * gap. */
typedef struct
{
    litryn_authored_core_form core; /* NONE for a node that is not a call. */
    litryn_authored_kind kind;
    litryn_authored_origin whole;
    size_t interior_start, interior_end; /* A container's or wrapper's body, between its braces. */
} break_step;

enum
{
    BREAK_DEPTH = 64,
    BREAK_HEADER = 256, /* A copied header (an item's, a span's, a list's) longer is refused. */
};

/* A wrapper's or container's body between its braces: a call's Content argument, or a fixed
 * scope's canonical `\\strong{`, `\\emph{`, `\\strike{` or `\\underline{`, whose closing brace
 * ends it. */
static litryn_result break_interior(const litryn_authored_text_edit_request *r,
                                    litryn_authored_content_scope scope,
                                    litryn_authored_handle node, break_step *step, bool *ok,
                                    litryn_authored_edit_measurement *work)
{
    *ok = false;
    const size_t start = step->whole.start, end = start + step->whole.length;
    if (step->core == LITRYN_AUTHORED_CORE_NONE)
    {
        static const char *const fixed[] = {"\\strong{", "\\emph{", "\\strike{", "\\underline{"};
        const size_t which = step->kind == LITRYN_AUTHORED_STRONG      ? 0
                             : step->kind == LITRYN_AUTHORED_EMPHASIS  ? 1
                             : step->kind == LITRYN_AUTHORED_UNDERLINE ? 3
                                                                       : 2;
        const size_t n = strlen(fixed[which]);
        unsigned char head[16], last;
        if (step->whole.length < n + 1)
        {
            return LITRYN_OK;
        }
        litryn_result status = litryn_source_copy(r->source, r->expected_revision, start, n, head);
        if (status == LITRYN_OK)
        {
            status = flow_byte(r, end - 1, &last, work);
        }
        work->context_bytes_inspected += n;
        if (status != LITRYN_OK || memcmp(head, fixed[which], n) || last != '}')
        {
            return status;
        }
        step->interior_start = start + n;
        step->interior_end = end - 1;
        *ok = true;
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    litryn_authored_handle content = litryn_authored_handle_null();
    for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(r->result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            content = entry.target;
        }
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(content))
    {
        return status;
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    const litryn_authored_content_scope body = {
        .content = content, .records = scope.records, .bytes = scope.bytes};
    status = litryn_edit_content_interior(r, body, &step->interior_start, &step->interior_end, work,
                                          &capability);
    *ok = status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          step->interior_start >= start && step->interior_end <= end &&
          step->interior_start <= step->interior_end;
    return status;
}

/* Whether [from, to) holds no line break and no more than BREAK_HEADER bytes: a header or a
 * closing copied to reopen or close a scope is written on one line. */
static litryn_result break_header(const litryn_authored_text_edit_request *r, size_t from,
                                  size_t to, bool *ok, litryn_authored_edit_measurement *work)
{
    *ok = to >= from && to - from <= BREAK_HEADER;
    for (size_t at = from; *ok && at < to; ++at)
    {
        unsigned char byte;
        const litryn_result status = flow_byte(r, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        *ok = byte != '\n' && byte != '\r';
    }
    return LITRYN_OK;
}

/* The spaces and tabs before `at` back to its line's start, or none when other bytes precede it
 * on its line. */
static litryn_result break_indent(const litryn_authored_text_edit_request *r, size_t at,
                                  size_t *out, litryn_authored_edit_measurement *work)
{
    *out = at;
    for (size_t k = at; k > 0 && at - k < BREAK_HEADER; --k)
    {
        unsigned char byte;
        const litryn_result status = flow_byte(r, k - 1, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\n' || byte == '\r')
        {
            *out = k;
            return LITRYN_OK;
        }
        if (byte != ' ' && byte != '\t')
        {
            return LITRYN_OK;
        }
    }
    *out = at > BREAK_HEADER ? at : 0;
    return LITRYN_OK;
}

/* The line endings a paragraph written beside a heading at [start, end) needs on each side to
 * stand apart from text there: none past a blank line, its body's brace or the source's edge
 * (only spaces between), one past a single line ending, two on the same line. A heading ends the
 * paragraph before it and starts the one after it wherever it is written (LANGUAGE "Blocks inside
 * a paragraph"), but a paragraph Enter writes beside it is ordinary text, which would otherwise
 * run on into that text. */
static litryn_result heading_separation(const litryn_authored_text_edit_request *r, size_t start,
                                        size_t end, size_t *before, size_t *after,
                                        litryn_authored_edit_measurement *work)
{
    *before = *after = 0;
    size_t lf = 0, cr = 0, at = end;
    unsigned char byte = 0;
    litryn_result status = LITRYN_OK;
    for (; at < r->expected_length; ++at)
    {
        status = flow_byte(r, at, &byte, work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
        lf += byte == '\n';
        cr += byte == '\r';
    }
    size_t lines = lf ? lf : cr;
    if (status != LITRYN_OK)
    {
        return status;
    }
    *after = at == r->expected_length || byte == '}' || lines >= 2 ? 0 : 2 - lines;
    lf = cr = 0;
    for (at = start; at > 0; --at)
    {
        status = flow_byte(r, at - 1, &byte, work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
        lf += byte == '\n';
        cr += byte == '\r';
    }
    lines = lf ? lf : cr;
    *before = at == 0 || byte == '{' || lines >= 2 ? 0 : 2 - lines;
    return status;
}

/* The header the second heading of a split is written with: `\\heading(level: …, style: …){`,
 * the two options as the heading writes them, so it is the same kind of heading; the id stays
 * with the first, as ids are unique, and so do the other options. *length 0 when an option is
 * written with something beside one Symbol or number (`out` holds BREAK_HEADER bytes). */
static litryn_result heading_header(const litryn_authored_text_edit_request *r,
                                    litryn_authored_handle heading, unsigned char *out,
                                    size_t *length, litryn_authored_edit_measurement *work)
{
    static const char *const keys[] = {"level", "style"};
    litryn_authored_origin values[2] = {{0}, {0}};
    *length = 0;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, heading, &info);
    ++work->authored_records_inspected;
    for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        litryn_authored_node_info binding;
        status = litryn_authored_result_entry(r->result, heading, e, &entry);
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            status = litryn_authored_result_node(r->result, entry.target, &binding);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT ||
            binding.kind != LITRYN_AUTHORED_BINDING || binding.entry_count != 1)
        {
            continue;
        }
        litryn_authored_name name;
        size_t segments = 0;
        litryn_authored_origin key;
        status = litryn_authored_result_name(r->result, entry.target, &name);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_name_segment_count(r->result, name, &segments);
        }
        if (status == LITRYN_OK && segments == 1)
        {
            status = litryn_authored_result_name_segment(r->result, name, 0, &key);
        }
        if (status != LITRYN_OK || segments != 1 || key.length != 5)
        {
            continue;
        }
        unsigned char spelling[5];
        status =
            litryn_authored_result_copy_origin(r->result, &key, r->source_id, r->source, spelling);
        work->context_bytes_inspected += key.length;
        for (size_t k = 0; status == LITRYN_OK && k < 2; ++k)
        {
            if (memcmp(spelling, keys[k], 5))
            {
                continue;
            }
            litryn_authored_entry value;
            litryn_authored_node_info held;
            status = litryn_authored_result_entry(r->result, entry.target, 0, &value);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, value.target, &held);
            }
            if (status == LITRYN_OK)
            {
                status = litryn_edit_node_whole(r->result, value.target, &values[k]);
            }
            work->authored_records_inspected += 3;
            if (status == LITRYN_OK &&
                (value.kind != LITRYN_AUTHORED_ENTRY_VALUE || held.issue_count ||
                 values[k].source_entry || values[k].length > 64))
            {
                return LITRYN_OK;
            }
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    static const char command[] = "\\heading";
    size_t used = sizeof(command) - 1;
    memcpy(out, command, used);
    for (size_t k = 0; k < 2; ++k)
    {
        if (!values[k].length)
        {
            continue;
        }
        const bool first = used == sizeof(command) - 1;
        memcpy(out + used, first ? "(" : ", ", first ? 1 : 2);
        used += first ? 1 : 2;
        memcpy(out + used, keys[k], 5);
        used += 5;
        out[used++] = ':';
        out[used++] = ' ';
        status = litryn_source_copy(r->source, r->expected_revision, values[k].start,
                                    values[k].length, out + used);
        work->source_bytes_copied += values[k].length;
        used += values[k].length;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (used > sizeof(command) - 1)
    {
        out[used++] = ')';
    }
    out[used++] = '{';
    *length = used;
    return LITRYN_OK;
}

/* The path from `scope`'s Content down to the edited Text (or, `gap`, an empty item's caret line),
 * each call with its body: w->found when it reaches it through Content, paragraphs, fixed scopes,
 * \\block, \\format, lists and their items and headings only. `at` is the Text's start or the gap's
 * position; `single` refuses an item of more than one paragraph (Enter's). */
typedef struct
{
    break_step path[BREAK_DEPTH];
    litryn_authored_handle handles[BREAK_DEPTH];
    size_t index[BREAK_DEPTH];                  /* Each level's index among its owner's children. */
    litryn_authored_handle owners[BREAK_DEPTH]; /* The node each level was found in. */
    litryn_authored_handle owner;               /* The one the Text was found in. */
    size_t depth, container, list;
    bool marker, found;
} break_walk_path;

static litryn_result break_walk(const litryn_authored_text_edit_request *r,
                                litryn_authored_content_scope scope, size_t at, bool gap,
                                bool single, break_walk_path *w,
                                litryn_authored_edit_measurement *work)
{
    break_step *const path = w->path;
    litryn_authored_handle *const handles = w->handles;
    size_t depth = 0, container = SIZE_MAX, list = SIZE_MAX;
    w->found = false;
    litryn_authored_handle owner = scope.content;
    litryn_result status = LITRYN_OK;
    if (gap)
    {
        status = litryn_authored_result_root_content(r->result, &owner);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    bool marker = false;
    for (size_t steps = 0;; ++steps)
    {
        if (gap && litryn_authored_handle_equal(owner, r->target))
        {
            marker = true;
            break;
        }
        litryn_authored_handle child;
        size_t index = 0;
        status = flow_child(r->result, owner, at, &child, &index, work);
        if (steps == 4 * BREAK_DEPTH)
        {
            return status;
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child) || depth == BREAK_DEPTH)
        {
            return status;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, child, &info);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (litryn_authored_handle_equal(child, r->target))
        {
            if (gap || info.kind != LITRYN_AUTHORED_TEXT)
            {
                return LITRYN_OK;
            }
            break;
        }
        break_step step = {.core = LITRYN_AUTHORED_CORE_NONE, .kind = info.kind};
        status = litryn_edit_node_whole(r->result, child, &step.whole);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || step.whole.source_entry)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, child, &construct);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            step.core = construct.core_form;
            if (step.core == LITRYN_AUTHORED_CORE_HEADING || step.core == LITRYN_AUTHORED_CORE_ITEM)
            {
                container = depth;
            }
            else if (step.core == LITRYN_AUTHORED_CORE_LIST)
            {
                list = depth;
            }
            else if (gap && list == SIZE_MAX && container == SIZE_MAX)
            {
                /* Above the list, from the root: into the body holding the gap. */
                litryn_authored_handle body = litryn_authored_handle_null();
                for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
                {
                    litryn_authored_entry entry;
                    litryn_authored_origin held;
                    status = litryn_authored_result_entry(r->result, child, e, &entry);
                    ++work->authored_records_inspected;
                    if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                    {
                        status = litryn_edit_node_whole(r->result, entry.target, &held);
                        ++work->authored_records_inspected;
                        if (status == LITRYN_OK && !held.source_entry && held.start <= at &&
                            at <= held.start + held.length)
                        {
                            body = entry.target;
                        }
                    }
                }
                if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body))
                {
                    return status;
                }
                owner = body;
                continue;
            }
            else if (step.core != LITRYN_AUTHORED_CORE_BLOCK &&
                     step.core != LITRYN_AUTHORED_CORE_STYLE)
            {
                /* A link (two would be made), a caption, a table, a note's text: their own rules.
                 */
                return LITRYN_OK;
            }
        }
        else if (info.kind != LITRYN_AUTHORED_CONTENT && info.kind != LITRYN_AUTHORED_PARAGRAPH &&
                 info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
                 info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE)
        {
            return LITRYN_OK;
        }
        path[depth] = step;
        w->index[depth] = index;
        w->owners[depth] = owner;
        handles[depth++] = child;
        if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            bool ok = false;
            status = break_interior(r, scope, child, &path[depth - 1], &ok, work);
            litryn_authored_handle content = litryn_authored_handle_null();
            for (size_t e = 0; status == LITRYN_OK && ok && e < info.entry_count; ++e)
            {
                litryn_authored_entry entry;
                status = litryn_authored_result_entry(r->result, child, e, &entry);
                ++work->authored_records_inspected;
                if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
                {
                    content = entry.target;
                }
            }
            if (status != LITRYN_OK || !ok || !litryn_authored_handle_is_valid(content))
            {
                return status;
            }
            if (single && container == depth - 1)
            {
                /* An item holding more than one paragraph (a blank line in its body) splits its
                 * paragraph inside it, as the structure planner does: not this rule's. */
                litryn_authored_node_info body;
                status = litryn_authored_result_node(r->result, content, &body);
                ++work->authored_records_inspected;
                size_t paragraphs = 0;
                for (size_t c = 0; status == LITRYN_OK && paragraphs < 2 && c < body.child_count;
                     ++c)
                {
                    litryn_authored_handle part;
                    litryn_authored_node_info held;
                    status = litryn_authored_result_child(r->result, content, c, &part);
                    if (status == LITRYN_OK)
                    {
                        status = litryn_authored_result_node(r->result, part, &held);
                        ++work->authored_records_inspected;
                    }
                    paragraphs += status == LITRYN_OK && held.kind == LITRYN_AUTHORED_PARAGRAPH;
                }
                if (status != LITRYN_OK || paragraphs > 1)
                {
                    return status;
                }
            }
            owner = content;
        }
        else
        {
            owner = child;
        }
    }
    w->depth = depth;
    w->owner = owner;
    w->container = container;
    w->list = list;
    w->marker = marker;
    w->found = true;
    return status;
}

/* A call's Content argument. */
static litryn_result join_body(const litryn_authored_result *result, litryn_authored_handle call,
                               litryn_authored_handle *out, litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, call, &info);
    ++work->authored_records_inspected;
    for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(result, call, e, &entry);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            *out = entry.target;
        }
    }
    return status;
}

/* The first text of the rest after a break, from `at` in `flow` (*out SIZE_MAX when the rest starts
 * at a call holding none): into the fixed scopes, spans and blocks it starts with, past the
 * spaces at their bodies' starts. */
static litryn_result break_rest(const litryn_authored_text_edit_request *r,
                                litryn_authored_content_scope scope, litryn_authored_handle flow,
                                size_t at, size_t *out, litryn_authored_edit_measurement *work)
{
    *out = SIZE_MAX;
    litryn_result status = LITRYN_OK;
    for (size_t level = 0; status == LITRYN_OK && level < BREAK_DEPTH; ++level)
    {
        litryn_authored_handle child;
        size_t index;
        status = flow_child(r->result, flow, at, &child, &index, work);
        litryn_authored_node_info info;
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(child))
        {
            status = litryn_authored_result_node(r->result, child, &info);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_TEXT)
        {
            *out = at;
            return LITRYN_OK;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH || info.kind == LITRYN_AUTHORED_CONTENT)
        {
            flow = child;
            continue;
        }
        break_step step = {.core = LITRYN_AUTHORED_CORE_NONE, .kind = info.kind};
        status = litryn_edit_node_whole(r->result, child, &step.whole);
        ++work->authored_records_inspected;
        litryn_authored_handle body = child;
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, child, &construct);
            ++work->authored_records_inspected;
            step.core = construct.core_form;
            if (status != LITRYN_OK || (step.core != LITRYN_AUTHORED_CORE_STYLE &&
                                        step.core != LITRYN_AUTHORED_CORE_BLOCK))
            {
                return status;
            }
            status = join_body(r->result, child, &body, work);
        }
        else if (info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
                 info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE)
        {
            return status;
        }
        bool ok = false;
        if (status == LITRYN_OK && !step.whole.source_entry && step.whole.start == at)
        {
            status = break_interior(r, scope, child, &step, &ok, work);
        }
        if (status != LITRYN_OK || !ok)
        {
            return status;
        }
        for (at = step.interior_start; status == LITRYN_OK && at < step.interior_end; ++at)
        {
            unsigned char byte;
            status = flow_byte(r, at, &byte, work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        flow = body;
    }
    return status;
}

/* The container rule (litryn_authored_container_break_plan). `anchored`, when valid, is the node
 * the anchored planner found a range in that holds a note's whole mark or an inline object, its
 * ends proved cuts or objects' edges: the range starts in r->target and the rule applies when that
 * Text's path ends in `anchored`, the range going first; `seed` is that planner's work. */
static litryn_result
container_break(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending,
                litryn_authored_handle anchored, litryn_authored_edit_measurement seed,
                bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                litryn_authored_edit_disposition *out_disposition,
                litryn_authored_edit_capability *out_capability,
                litryn_authored_edit_measurement *out_measurement)
{
    *out_applies = false;
    const bool spans = litryn_authored_handle_is_valid(anchored);
    litryn_authored_edit_measurement work = seed;
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry)
    {
        return status;
    }
    size_t from = r->selection.start, to = from + r->selection.length;
    /* An empty item's caret line is its empty Content, a gap (LANGUAGE "Notes": an empty `\item{}`
     * holds one caret line), whose target is that Content: the path to it is found from the
     * file's root. */
    const bool gap = r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    if (gap ? from != to || spans
            : (from < a.start || (spans ? from > a.start + a.length : to > a.start + a.length)))
    {
        return LITRYN_OK;
    }
    /* The path down to the Text or the gap, each call with its body. */
    break_walk_path walk;
    status = break_walk(r, scope, gap ? from : a.start, gap, false, &walk, &work);
    if (status != LITRYN_OK || !walk.found ||
        (spans && !litryn_authored_handle_equal(walk.owner, anchored)))
    {
        return status;
    }
    break_step *const path = walk.path;
    const litryn_authored_handle *const handles = walk.handles;
    const size_t depth = walk.depth, container = walk.container, list = walk.list;
    const bool marker = walk.marker;
    if (container == SIZE_MAX || (path[container].core == LITRYN_AUTHORED_CORE_ITEM &&
                                  (list == SIZE_MAX || list > container)))
    {
        return LITRYN_OK;
    }
    /* Below the container: its paragraph and the fixed scopes and spans the text is in, each
     * closed before the break and reopened after it with its own bytes. */
    size_t wrappers[BREAK_DEPTH], count = 0;
    for (size_t i = container + 1; i < depth; ++i)
    {
        if (path[i].core == LITRYN_AUTHORED_CORE_LIST ||
            path[i].core == LITRYN_AUTHORED_CORE_BLOCK ||
            path[i].core == LITRYN_AUTHORED_CORE_HEADING ||
            path[i].core == LITRYN_AUTHORED_CORE_ITEM)
        {
            return LITRYN_OK;
        }
        if (path[i].kind == LITRYN_AUTHORED_STRONG || path[i].kind == LITRYN_AUTHORED_EMPHASIS ||
            path[i].kind == LITRYN_AUTHORED_STRIKE || path[i].kind == LITRYN_AUTHORED_UNDERLINE ||
            path[i].core == LITRYN_AUTHORED_CORE_STYLE)
        {
            bool ok = true;
            if (path[i].core == LITRYN_AUTHORED_CORE_NONE)
            {
                status = break_interior(r, scope, handles[i], &path[i], &ok, &work);
            }
            bool one_line = false;
            if (status == LITRYN_OK && ok)
            {
                status =
                    break_header(r, path[i].whole.start, path[i].interior_start, &one_line, &work);
            }
            if (status == LITRYN_OK && ok && one_line)
            {
                status = break_header(r, path[i].interior_end,
                                      path[i].whole.start + path[i].whole.length, &one_line, &work);
            }
            if (status != LITRYN_OK || !ok || !one_line)
            {
                return status;
            }
            wrappers[count++] = i;
        }
    }
    const break_step *const box = &path[container];
    const bool heading = box->core == LITRYN_AUTHORED_CORE_HEADING;
    size_t inner_start = count ? path[wrappers[count - 1]].interior_start : box->interior_start;
    size_t inner_end = count ? path[wrappers[count - 1]].interior_end : box->interior_end;
    if (from < inner_start || to > inner_end || (marker && (count || from != to)))
    {
        return LITRYN_OK;
    }
    bool cut = true;
    if (!marker && !spans)
    {
        status = flow_cut(r, r->target, from, &cut, &work);
        if (status == LITRYN_OK && cut && to != from)
        {
            status = flow_cut(r, r->target, to, &cut, &work);
        }
    }
    if (status != LITRYN_OK || !cut)
    {
        return status;
    }
    /* A caret at a scope's edge cuts outside it, so no scope is left empty: the scope goes whole
     * to the side its text is on, innermost first. The rest's caret is found from the flow the
     * cut stands in. */
    litryn_authored_handle rest_flow = walk.owner;
    for (bool moved = !marker && from == to; status == LITRYN_OK && moved && count;)
    {
        const break_step *s = &path[wrappers[count - 1]];
        bool at_start = false, at_end = false;
        status = flow_blank(r, s->interior_start, from, &at_start, &work);
        if (status == LITRYN_OK && !at_start)
        {
            status = flow_blank(r, from, s->interior_end, &at_end, &work);
        }
        moved = at_start || at_end;
        if (moved)
        {
            from = to = at_start ? s->whole.start : s->whole.start + s->whole.length;
            rest_flow = walk.owners[wrappers[count - 1]];
            --count;
            inner_start = count ? path[wrappers[count - 1]].interior_start : box->interior_start;
            inner_end = count ? path[wrappers[count - 1]].interior_end : box->interior_end;
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* What stays on each side of the cut: none when only spaces and the wrappers' own braces lie
     * between it and the container's braces. */
    bool before = false, after = false;
    if (!marker)
    {
        bool blank = true;
        size_t at = box->interior_start;
        for (size_t w = 0; status == LITRYN_OK && blank && w < count; ++w)
        {
            status = flow_blank(r, at, path[wrappers[w]].whole.start, &blank, &work);
            at = path[wrappers[w]].interior_start;
        }
        if (status == LITRYN_OK && blank)
        {
            status = flow_blank(r, at, from, &blank, &work);
        }
        before = !blank;
        blank = true;
        at = to;
        for (size_t w = count; status == LITRYN_OK && blank && w-- > 0;)
        {
            const break_step *s = &path[wrappers[w]];
            status = flow_blank(r, at, s->interior_end, &blank, &work);
            at = s->whole.start + s->whole.length;
        }
        if (status == LITRYN_OK && blank)
        {
            status = flow_blank(r, at, box->interior_end, &blank, &work);
        }
        after = !blank;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    /* A heading or an item left with no text has no caret (LANGUAGE "\heading", "Lists"). */
    if (!marker && !before && !after)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const size_t box_end = box->whole.start + box->whole.length;
    /* The line endings a paragraph written before or after the heading needs. */
    size_t lead_lines = 0, trail_lines = 0;
    if (heading)
    {
        status = heading_separation(r, box->whole.start, box_end, &lead_lines, &trail_lines, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    /* Split inside, a heading's rest is a heading of the same level and style. */
    unsigned char rest_header[BREAK_HEADER];
    size_t rest_header_length = 0;
    if (heading && before && after)
    {
        status = heading_header(r, handles[container], rest_header, &rest_header_length, &work);
        if (status != LITRYN_OK || !rest_header_length)
        {
            return status != LITRYN_OK
                       ? status
                       : litryn_edit_unsupported(
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY, work, out_plan,
                             out_disposition, out_capability, out_measurement);
        }
    }
    /* The bytes a step copies: the container's line indent, its header (an item's), the list's
     * header and closing (an empty item ending the list), and the spaces before the item. */
    const break_step *const outer = list != SIZE_MAX ? &path[list] : NULL;
    const size_t line_from = heading ? box->whole.start : outer ? outer->whole.start : 0;
    size_t indent_start = line_from;
    status = break_indent(r, line_from, &indent_start, &work);
    size_t gap_start = box->whole.start; /* Spaces before the item, back to its previous sibling. */
    for (; !heading && status == LITRYN_OK && gap_start > outer->interior_start; --gap_start)
    {
        unsigned char byte;
        status = flow_byte(r, gap_start - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    bool one_line = true;
    if (status == LITRYN_OK && !heading)
    {
        status = break_header(r, box->whole.start, box->interior_start, &one_line, &work);
    }
    if (status != LITRYN_OK || !one_line || box->whole.start - gap_start > BREAK_HEADER)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                             work, out_plan, out_disposition, out_capability,
                                             out_measurement);
    }
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_single_line_ending_bytes(ending, &separator, &separator_length);
    static const unsigned char blank[] = "\\blankline{}";
    const size_t blank_length = sizeof(blank) - 1;
    /* An empty item (its body empty, its caret line a gap) ends its list there: it becomes an empty
     * ordinary paragraph after the list, the items after it a list of their own. */
    bool last_item = false, first_item = false;
    size_t next_start = box_end;
    if (marker)
    {
        if (heading)
        {
            *out_applies = false;
            return LITRYN_OK;
        }
        first_item = gap_start == outer->interior_start;
        for (; status == LITRYN_OK && next_start < outer->interior_end; ++next_start)
        {
            unsigned char byte;
            status = flow_byte(r, next_start, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        last_item = next_start == outer->interior_end;
        bool header = false, closing = false;
        if (status == LITRYN_OK)
        {
            status = break_header(r, outer->whole.start, outer->interior_start, &header, &work);
        }
        if (status == LITRYN_OK)
        {
            status = break_header(r, outer->interior_end, outer->whole.start + outer->whole.length,
                                  &closing, &work);
        }
        if (status != LITRYN_OK || ((!header || !closing) && !(first_item && last_item)))
        {
            return status != LITRYN_OK
                       ? status
                       : litryn_edit_unsupported(
                             LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY, work, out_plan,
                             out_disposition, out_capability, out_measurement);
        }
    }
    /* One payload, the edits pointing into it. */
    size_t capacity = 6 * separator_length + 3 * BREAK_HEADER + 2 * blank_length + 16 +
                      (line_from - indent_start) * 2;
    for (size_t w = 0; w < count; ++w)
    {
        const break_step *s = &path[wrappers[w]];
        capacity += (s->interior_start - s->whole.start) +
                    (s->whole.start + s->whole.length - s->interior_end);
    }
    capacity += (box_end - box->interior_end) + (box->interior_start - box->whole.start);
    if (outer)
    {
        capacity += outer->interior_start - outer->whole.start +
                    (outer->whole.start + outer->whole.length - outer->interior_end) +
                    (box->whole.start - gap_start);
    }
    unsigned char *payload = NULL;
    status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t used = 0;
#define BREAK_PUT(bytes, n) \
    do \
    { \
        memcpy(payload + used, (bytes), (n)); \
        used += (n); \
    } while (0)
#define BREAK_COPY(start, n) \
    do \
    { \
        if (status == LITRYN_OK && (n)) \
        { \
            status = \
                litryn_source_copy(r->source, r->expected_revision, (start), (n), payload + used); \
            work.source_bytes_copied += (n); \
            used += (n); \
        } \
    } while (0)
#define BREAK_SEPARATOR() \
    do \
    { \
        BREAK_PUT(separator, separator_length); \
        BREAK_PUT(separator, separator_length); \
        BREAK_COPY(indent_start, line_from - indent_start); \
    } while (0)
    /* Between two items: the spaces before this one, or a line break when it has none. */
#define BREAK_GAP() \
    do \
    { \
        if (box->whole.start > gap_start) \
        { \
            BREAK_COPY(gap_start, box->whole.start - gap_start); \
        } \
        else \
        { \
            BREAK_PUT(separator, separator_length); \
        } \
    } while (0)
    litryn_authored_plan_edit edits[3];
    size_t edit_count = 0, post = 0;
    bool post_blank = false, post_gap = false, edge = false;
    if (marker)
    {
        const size_t list_end = outer->whole.start + outer->whole.length;
        if (first_item && last_item)
        {
            /* The list's only item: the list becomes the empty paragraph. */
            BREAK_PUT(blank, blank_length);
            edits[edit_count++] = (litryn_authored_plan_edit){
                outer->whole.start, list_end - outer->whole.start, payload, used};
            post = outer->whole.start;
        }
        else if (last_item)
        {
            /* The last item goes, with the spaces before it; the paragraph follows the list. */
            edits[edit_count++] =
                (litryn_authored_plan_edit){gap_start, box_end - gap_start, NULL, 0};
            BREAK_SEPARATOR();
            post = list_end - (box_end - gap_start) + used;
            BREAK_PUT(blank, blank_length);
            edits[edit_count++] = (litryn_authored_plan_edit){list_end, 0, payload, used};
        }
        else if (first_item)
        {
            /* The first item goes, with the spaces after it; the paragraph precedes the list. */
            BREAK_PUT(blank, blank_length);
            BREAK_SEPARATOR();
            edits[edit_count++] = (litryn_authored_plan_edit){outer->whole.start, 0, payload, used};
            edits[edit_count++] = (litryn_authored_plan_edit){
                box->whole.start, next_start - box->whole.start, NULL, 0};
            post = outer->whole.start;
        }
        else
        {
            /* Between items: the list closes before it and opens again after it. */
            BREAK_COPY(outer->interior_end, list_end - outer->interior_end);
            BREAK_SEPARATOR();
            post = gap_start + used;
            BREAK_PUT(blank, blank_length);
            BREAK_SEPARATOR();
            BREAK_COPY(outer->whole.start, outer->interior_start - outer->whole.start);
            edits[edit_count++] =
                (litryn_authored_plan_edit){gap_start, next_start - gap_start, payload, used};
        }
        post_blank = true;
    }
    else if (!before)
    {
        /* At the start: an empty paragraph (an empty item) before it; the caret stays in it. */
        if (heading)
        {
            for (size_t i = 0; i < lead_lines; ++i)
            {
                BREAK_PUT(separator, separator_length);
            }
            BREAK_PUT(blank, blank_length);
            BREAK_SEPARATOR();
        }
        else
        {
            BREAK_COPY(box->whole.start, box->interior_start - box->whole.start);
            BREAK_COPY(box->interior_end, box_end - box->interior_end);
            BREAK_GAP();
        }
        edits[edit_count++] = (litryn_authored_plan_edit){box->whole.start, 0, payload, used};
        if (to != from)
        {
            edits[edit_count++] = (litryn_authored_plan_edit){from, to - from, NULL, 0};
        }
        post = from + used;
    }
    else if (!after)
    {
        /* At the end: an empty paragraph (an empty item) after it, which takes the caret. */
        if (to != from)
        {
            edits[edit_count++] = (litryn_authored_plan_edit){from, to - from, NULL, 0};
        }
        if (heading)
        {
            BREAK_SEPARATOR();
            post = box_end - (to - from) + used;
            BREAK_PUT(blank, blank_length);
            for (size_t i = 0; i < trail_lines; ++i)
            {
                BREAK_PUT(separator, separator_length);
            }
        }
        else
        {
            BREAK_GAP();
            BREAK_COPY(box->whole.start, box->interior_start - box->whole.start);
            post = box_end - (to - from) + used;
            BREAK_COPY(box->interior_end, box_end - box->interior_end);
            post_gap = true;
        }
        edits[edit_count++] = (litryn_authored_plan_edit){box_end, 0, payload, used};
        post_blank = heading;
    }
    else
    {
        /* Inside: the scopes close, the container ends, and what follows the cut starts the next
         * heading (a heading's level and style) or item (an item's header), its scopes reopened
         * outer first, the container's closing staying where it is written. */
        for (size_t w = count; w-- > 0;)
        {
            const break_step *s = &path[wrappers[w]];
            BREAK_COPY(s->interior_end, s->whole.start + s->whole.length - s->interior_end);
        }
        BREAK_COPY(box->interior_end, box_end - box->interior_end);
        if (heading)
        {
            BREAK_SEPARATOR();
            BREAK_PUT(rest_header, rest_header_length);
        }
        else
        {
            BREAK_GAP();
            BREAK_COPY(box->whole.start, box->interior_start - box->whole.start);
        }
        for (size_t w = 0; w < count; ++w)
        {
            const break_step *s = &path[wrappers[w]];
            BREAK_COPY(s->whole.start, s->interior_start - s->whole.start);
        }
        size_t spaces = to, lines = 0, returns = 0;
        for (; status == LITRYN_OK && spaces < inner_end; ++spaces)
        {
            unsigned char byte;
            status = flow_byte(r, spaces, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
            lines += byte == '\n';
            returns += byte == '\r';
        }
        /* Between two paragraphs of an item: the blank line and the spaces round it go, the next
         * paragraph starting the next item. */
        size_t lead = from;
        for (; status == LITRYN_OK && !count && lead > inner_start; --lead)
        {
            unsigned char byte;
            status = flow_byte(r, lead - 1, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
            lines += byte == '\n';
            returns += byte == '\r';
        }
        const bool separated = !count && (lines >= 2 || (!lines && returns >= 2));
        if (!separated)
        {
            lead = from;
        }
        /* The caret goes to the rest's first text: in this Text, or in the scopes and blocks the
         * rest starts with. A selection's end at a scope's edge would leave the scope empty, and
         * refuses. */
        size_t caret = spaces;
        for (size_t i = depth; separated && i-- > container + 1;)
        {
            /* The next paragraph is a sibling of this one's in the item's body. */
            if (path[i].kind == LITRYN_AUTHORED_PARAGRAPH)
            {
                rest_flow = walk.owners[i];
                break;
            }
        }
        if (status == LITRYN_OK && (spans || spaces < a.start || spaces >= a.start + a.length))
        {
            status = break_rest(r, scope, rest_flow, spaces, &caret, &work);
            /* A call holding no text (a note's mark, an inline object, a reference or a field)
             * gives the caret no text to stand in: refused, pending a caret on its stop. */
            edge = caret == SIZE_MAX;
            caret = edge ? spaces : caret;
        }
        for (size_t w = 0; status == LITRYN_OK && !edge && from != to && w < count; ++w)
        {
            bool empty = false;
            status = flow_blank(r, path[wrappers[w]].interior_start, from, &empty, &work);
            if (status == LITRYN_OK && !empty)
            {
                status = flow_blank(r, to, path[wrappers[w]].interior_end, &empty, &work);
            }
            edge = empty;
        }
        /* Spaces the rest starts with stay as written, showing nothing at its start, so a join
         * gives the bytes back; the caret goes past them to the rest's first text. */
        const size_t cut_end = separated ? spaces : to;
        post = caret - (cut_end - lead) + used;
        edits[edit_count++] = (litryn_authored_plan_edit){lead, cut_end - lead, payload, used};
    }
#undef BREAK_PUT
#undef BREAK_COPY
#undef BREAK_SEPARATOR
#undef BREAK_GAP
    /* In source order, as a batch takes them. */
    for (size_t i = 1; i < edit_count; ++i)
    {
        for (size_t k = i; k > 0 && edits[k].start < edits[k - 1].start; --k)
        {
            const litryn_authored_plan_edit swap = edits[k];
            edits[k] = edits[k - 1];
            edits[k - 1] = swap;
        }
    }
    litryn_authored_edit_capability capability =
        edge ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY : LITRYN_AUTHORED_EDIT_CAPABLE;
    if (status == LITRYN_OK && !edge)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, edits, edit_count, &work,
                                               &capability);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        const size_t footprint_start = edits[0].start;
        const size_t footprint_end =
            edits[edit_count - 1].start + edits[edit_count - 1].delete_length;
        const litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            edits, edit_count, footprint_start, footprint_end, post, 0, affinity, affinity,
            LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
            out_disposition, out_capability, out_measurement);
        if (status == LITRYN_OK && *out_plan && (post_blank || post_gap))
        {
            /* The new empty paragraph's marker, or the new empty item's caret line. */
            litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
                post_blank ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                           : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        }
    }
    else if (status == LITRYN_OK)
    {
        status = litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                         out_capability, out_measurement);
    }
    litryn_deallocate(allocator, payload, capacity, 1);
    return status;
}

/* Enter in a caption's own text (EDITING "Enter in a heading or a list item"). A figure holds
 * one caption of one paragraph: at the caption's text's end the empty paragraph goes after the
 * figure, in its text's body style, and takes the caret; elsewhere in a caption Enter refuses
 * (UNSUPPORTED_PROFILE). *out_applies is false when the edit is in no caption's text. */
static litryn_result caption_break(litryn_allocator allocator,
                                   const litryn_authored_text_edit_request *r,
                                   litryn_authored_content_scope scope,
                                   litryn_authored_edit_line_ending ending, bool *out_applies,
                                   litryn_authored_text_edit_plan **out_plan,
                                   litryn_authored_edit_disposition *out_disposition,
                                   litryn_authored_edit_capability *out_capability,
                                   litryn_authored_edit_measurement *out_measurement)
{
    *out_applies = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    const size_t from = r->selection.start, to = from + r->selection.length;
    if (status != LITRYN_OK || a.source_entry ||
        r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START || from < a.start ||
        to > a.start + a.length)
    {
        return status;
    }
    /* The path down to the Text: through a figure, then its caption. */
    break_step figure = {.core = LITRYN_AUTHORED_CORE_NONE}, caption = figure;
    litryn_authored_handle owner = scope.content;
    for (size_t steps = 0;; ++steps)
    {
        litryn_authored_handle child;
        size_t index = 0;
        status = flow_child(r->result, owner, a.start, &child, &index, &work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child) ||
            steps == 4 * BREAK_DEPTH)
        {
            return status;
        }
        if (litryn_authored_handle_equal(child, r->target))
        {
            break;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, child, &info);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            if (info.kind != LITRYN_AUTHORED_CONTENT && info.kind != LITRYN_AUTHORED_PARAGRAPH &&
                info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
                info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE)
            {
                return LITRYN_OK;
            }
            owner = child;
            continue;
        }
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, child, &construct);
        ++work.authored_records_inspected;
        break_step step = {.core = construct.core_form, .kind = info.kind};
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &step.whole);
            ++work.authored_records_inspected;
        }
        if (status != LITRYN_OK || step.whole.source_entry)
        {
            return status;
        }
        if (step.core == LITRYN_AUTHORED_CORE_CAPTION && figure.core != LITRYN_AUTHORED_CORE_NONE &&
            caption.core == LITRYN_AUTHORED_CORE_NONE)
        {
            caption = step;
        }
        else if (step.core == LITRYN_AUTHORED_CORE_FIGURE &&
                 caption.core == LITRYN_AUTHORED_CORE_NONE)
        {
            figure = step;
        }
        else if (step.core != LITRYN_AUTHORED_CORE_BLOCK && step.core != LITRYN_AUTHORED_CORE_STYLE)
        {
            return LITRYN_OK;
        }
        litryn_authored_handle content = litryn_authored_handle_null();
        for (size_t e = 0; status == LITRYN_OK && e < info.entry_count; ++e)
        {
            litryn_authored_entry entry;
            status = litryn_authored_result_entry(r->result, child, e, &entry);
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
            {
                content = entry.target;
            }
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(content))
        {
            return status;
        }
        if (step.core == LITRYN_AUTHORED_CORE_CAPTION || step.core == LITRYN_AUTHORED_CORE_FIGURE)
        {
            bool ok = false;
            status = break_interior(r, scope, child,
                                    step.core == LITRYN_AUTHORED_CORE_CAPTION ? &caption : &figure,
                                    &ok, &work);
            if (status != LITRYN_OK || !ok)
            {
                return status;
            }
        }
        owner = content;
    }
    if (caption.core == LITRYN_AUTHORED_CORE_NONE)
    {
        return LITRYN_OK;
    }
    *out_applies = true;
    /* Only spaces and closings between the caret and the figure's end: the caption's text's end. */
    const size_t figure_end = figure.whole.start + figure.whole.length;
    const size_t caption_end = caption.whole.start + caption.whole.length;
    bool at_end = from == to;
    if (at_end)
    {
        status = flow_blank(r, to, caption.interior_end, &at_end, &work);
    }
    if (status == LITRYN_OK && at_end)
    {
        status = flow_blank(r, caption_end, figure.interior_end, &at_end, &work);
    }
    if (status != LITRYN_OK || !at_end)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE, work,
                                             out_plan, out_disposition, out_capability,
                                             out_measurement);
    }
    /* The line endings after the figure, spaces aside, up to what follows it: an empty paragraph
     * needs a blank line before it and one after it unless the body ends there. */
    size_t lines = 0, at = figure_end;
    bool ends = false;
    for (; status == LITRYN_OK && at < r->expected_length && lines < 2; ++at)
    {
        unsigned char byte;
        status = flow_byte(r, at, &byte, &work);
        if (status != LITRYN_OK || (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r'))
        {
            ends = status == LITRYN_OK && byte == '}';
            break;
        }
        if (byte == '\n' || byte == '\r')
        {
            unsigned char next = 0;
            if (byte == '\r' && at + 1 < r->expected_length)
            {
                status = flow_byte(r, at + 1, &next, &work);
                at += next == '\n';
            }
            ++lines;
        }
    }
    ends = ends || at >= r->expected_length;
    if (status != LITRYN_OK)
    {
        return status;
    }
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_single_line_ending_bytes(ending, &separator, &separator_length);
    static const unsigned char blank[] = "\\blankline{}";
    unsigned char payload[4 * 2 + sizeof(blank)];
    size_t used = 0;
    for (int k = 0; k < 2; ++k)
    {
        memcpy(payload + used, separator, separator_length);
        used += separator_length;
    }
    const size_t post = figure_end + used;
    memcpy(payload + used, blank, sizeof(blank) - 1);
    used += sizeof(blank) - 1;
    for (size_t k = ends || lines >= 2 ? 2 : lines; k < 2; ++k)
    {
        memcpy(payload + used, separator, separator_length);
        used += separator_length;
    }
    const litryn_authored_plan_edit edit = {figure_end, 0, payload, used};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, from, to, post, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
        out_measurement);
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    return status;
}

litryn_result litryn_authored_container_break_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending, bool *out_applies,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !r || !out_applies || !out_plan ||
        !out_disposition || !out_capability)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result status =
        container_break(allocator, r, scope, ending, litryn_authored_handle_null(),
                        (litryn_authored_edit_measurement){0}, out_applies, out_plan,
                        out_disposition, out_capability, out_measurement);
    if (status != LITRYN_OK || *out_applies)
    {
        return status;
    }
    return caption_break(allocator, r, scope, ending, out_applies, out_plan, out_disposition,
                         out_capability, out_measurement);
}

/* Whether only spaces and the headers (`start`) or closings of the fixed scopes and spans of the
 * path's levels from `first` down lie between `edge` (the body's or paragraph's start or end
 * above them) and `at`. */
static litryn_result join_edge(const litryn_authored_text_edit_request *r,
                               litryn_authored_content_scope scope, break_walk_path *w,
                               size_t first, size_t edge, size_t at, bool start, bool *ok,
                               litryn_authored_edit_measurement *work)
{
    *ok = true;
    litryn_result status = LITRYN_OK;
    for (size_t i = first; status == LITRYN_OK && *ok && i < w->depth; ++i)
    {
        break_step *s = &w->path[i];
        if (s->core == LITRYN_AUTHORED_CORE_NONE &&
            (s->kind == LITRYN_AUTHORED_CONTENT || s->kind == LITRYN_AUTHORED_PARAGRAPH))
        {
            continue;
        }
        if (s->kind != LITRYN_AUTHORED_STRONG && s->kind != LITRYN_AUTHORED_EMPHASIS &&
            s->kind != LITRYN_AUTHORED_STRIKE && s->kind != LITRYN_AUTHORED_UNDERLINE &&
            s->core != LITRYN_AUTHORED_CORE_STYLE)
        {
            *ok = false;
            break;
        }
        if (s->core == LITRYN_AUTHORED_CORE_NONE)
        {
            status = break_interior(r, scope, w->handles[i], s, ok, work);
        }
        if (status == LITRYN_OK && *ok)
        {
            status = start ? flow_blank(r, edge, s->whole.start, ok, work)
                           : flow_blank(r, s->whole.start + s->whole.length, edge, ok, work);
            edge = start ? s->interior_start : s->interior_end;
        }
    }
    if (status == LITRYN_OK && *ok)
    {
        status = start ? flow_blank(r, edge, at, ok, work) : flow_blank(r, at, edge, ok, work);
    }
    return status;
}

/* The call of core form `core` in `flow` (through a paragraph holding it) whose source starts at
 * `start` or, SIZE_MAX, ends at `end`, with its body; *found false when there is none. */
static litryn_result join_sibling(const litryn_authored_text_edit_request *r,
                                  litryn_authored_content_scope scope, litryn_authored_handle flow,
                                  size_t start, size_t end, litryn_authored_core_form core,
                                  break_step *out, litryn_authored_handle *call, bool *found,
                                  litryn_authored_edit_measurement *work)
{
    *found = false;
    const size_t at = start != SIZE_MAX ? start : end - 1;
    litryn_authored_handle owner = flow, child;
    litryn_result status = LITRYN_OK;
    for (int level = 0; status == LITRYN_OK && level < 2; ++level)
    {
        size_t index;
        status = flow_child(r->result, owner, at, &child, &index, work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
        {
            return status;
        }
        litryn_authored_node_info info;
        status = litryn_authored_result_node(r->result, child, &info);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            owner = child;
            continue;
        }
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            return LITRYN_OK;
        }
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, child, &construct);
        ++work->authored_records_inspected;
        *out = (break_step){.core = construct.core_form, .kind = info.kind};
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &out->whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || out->core != core || out->whole.source_entry ||
            (start != SIZE_MAX ? out->whole.start != start
                               : out->whole.start + out->whole.length != end))
        {
            return status;
        }
        if (call)
        {
            *call = child;
        }
        return break_interior(r, scope, child, out, found, work);
    }
    return status;
}

/* The Content holding the path's level `level`: the scope's, an owning Content or a call's body. */
static litryn_result join_flow(const litryn_authored_result *result, const break_walk_path *w,
                               size_t level, litryn_authored_content_scope scope,
                               litryn_authored_handle *out, litryn_authored_edit_measurement *work)
{
    if (!level)
    {
        *out = scope.content;
        return LITRYN_OK;
    }
    if (w->path[level - 1].kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return join_body(result, w->handles[level - 1], out, work);
    }
    *out = w->handles[level - 1];
    return LITRYN_OK;
}

/* Whether `node` may stand in a heading's body: no block-level call. */
static litryn_result join_inline(const litryn_authored_result *result, litryn_authored_handle node,
                                 bool *ok, litryn_authored_edit_measurement *work)
{
    *ok = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
        info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        *ok = status == LITRYN_OK && info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR &&
              info.kind != LITRYN_AUTHORED_PARAGRAPH && !info.issue_count;
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(result, node, &construct);
    ++work->authored_records_inspected;
    switch (status == LITRYN_OK ? construct.core_form : LITRYN_AUTHORED_CORE_HEADING)
    {
        case LITRYN_AUTHORED_CORE_NONE:
        case LITRYN_AUTHORED_CORE_STYLE:
        case LITRYN_AUTHORED_CORE_CODE:
        case LITRYN_AUTHORED_CORE_LINK:
        case LITRYN_AUTHORED_CORE_REF:
        case LITRYN_AUTHORED_CORE_PAGE_NUMBER:
        case LITRYN_AUTHORED_CORE_PAGE_COUNT:
        case LITRYN_AUTHORED_CORE_NOTE:
        case LITRYN_AUTHORED_CORE_ANCHORED:
            *ok = !info.issue_count;
            break;
        default:
            break;
    }
    return status;
}

/* The paragraph of `flow` holding source position `at`: a Paragraph node of a story's Content, or
 * the run of a body's children between its separators. [*start, *end) is its source, *ok whether
 * it is ordinary text a heading's body can take (no block-level call in it). */
static litryn_result join_run(const litryn_authored_text_edit_request *r,
                              litryn_authored_handle flow, size_t at, size_t *start, size_t *end,
                              bool *ok, litryn_authored_edit_measurement *work)
{
    *ok = false;
    litryn_authored_handle child;
    size_t index = 0;
    litryn_result status = flow_child(r->result, flow, at, &child, &index, work);
    litryn_authored_node_info info;
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(child))
    {
        status = litryn_authored_result_node(r->result, child, &info);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
    {
        return status;
    }
    litryn_authored_handle owner = flow;
    size_t first = index, last = index, count = 0;
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
    {
        owner = child;
        first = 0;
        last = info.child_count ? info.child_count - 1 : 0;
        if (!info.child_count || info.issue_count)
        {
            return status;
        }
    }
    else
    {
        litryn_authored_node_info held;
        status = litryn_authored_result_node(r->result, flow, &held);
        ++work->authored_records_inspected;
        count = status == LITRYN_OK ? held.child_count : 0;
        /* Out to the separators around it. */
        for (bool more = true; status == LITRYN_OK && more && first > 0;)
        {
            status = litryn_authored_result_child(r->result, flow, first - 1, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &held);
                ++work->authored_records_inspected;
            }
            more = status == LITRYN_OK && held.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
            first -= more;
        }
        for (bool more = true; status == LITRYN_OK && more && last + 1 < count;)
        {
            status = litryn_authored_result_child(r->result, flow, last + 1, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &held);
                ++work->authored_records_inspected;
            }
            more = status == LITRYN_OK && held.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
            last += more;
        }
    }
    litryn_authored_origin whole;
    for (size_t c = first; status == LITRYN_OK && c <= last; ++c)
    {
        bool fits = false;
        status = format_child(r->result, owner, c, &child, &whole, work);
        if (status == LITRYN_OK)
        {
            status = join_inline(r->result, child, &fits, work);
        }
        if (status != LITRYN_OK || !fits || whole.source_entry)
        {
            return status;
        }
        if (c == first)
        {
            *start = whole.start;
        }
        if (c == last)
        {
            *end = whole.start + whole.length;
        }
    }
    *ok = status == LITRYN_OK;
    return status;
}

/* Backspace at the start of a heading's text (EDITING "Enter in a heading or a list item"): after
 * a heading of the same level and style, the two join, the inverse of Enter's split; else the
 * heading becomes an ordinary paragraph, with the line endings that set it apart from text
 * written beside it. */
static litryn_result
heading_start_join(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                   litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending,
                   break_walk_path *w, size_t at, litryn_authored_edit_measurement work,
                   bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                   litryn_authored_edit_disposition *out_disposition,
                   litryn_authored_edit_capability *out_capability,
                   litryn_authored_edit_measurement *out_measurement)
{
    const size_t c = w->container;
    const break_step heading = w->path[c];
    bool ok = false;
    litryn_result status =
        join_edge(r, scope, w, c + 1, heading.interior_start, at, true, &ok, &work);
    if (status != LITRYN_OK || !ok)
    {
        return status;
    }
    /* The heading before, past the spaces between, in the heading's flow. */
    const size_t up = c && w->path[c - 1].kind == LITRYN_AUTHORED_PARAGRAPH ? c - 1 : c;
    litryn_authored_handle flow = litryn_authored_handle_null();
    status = join_flow(r->result, w, up, scope, &flow, &work);
    size_t end = heading.whole.start;
    for (; status == LITRYN_OK && end > 0; --end)
    {
        unsigned char byte;
        status = flow_byte(r, end - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    /* An empty paragraph before: it goes, and the heading stays, as Word removes the empty
     * paragraph Enter at the heading's start left (the marker's own planner). */
    if (status == LITRYN_OK && end > 0)
    {
        litryn_authored_handle other = litryn_authored_handle_null();
        size_t index = 0;
        status = flow_child(r->result, flow, end - 1, &other, &index, &work);
        litryn_authored_node_info info = {0};
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(other))
        {
            status = litryn_authored_result_node(r->result, other, &info);
            ++work.authored_records_inspected;
        }
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count == 1)
        {
            status = litryn_authored_result_child(r->result, other, 0, &other);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, other, &info);
                ++work.authored_records_inspected;
            }
        }
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            !info.child_count && !info.entry_count)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, other, &construct);
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE)
            {
                return LITRYN_OK;
            }
        }
    }
    break_step before = {0};
    bool found = false;
    if (status == LITRYN_OK && end > 0)
    {
        status = join_sibling(r, scope, flow, SIZE_MAX, end, LITRYN_AUTHORED_CORE_HEADING, &before,
                              NULL, &found, &work);
    }
    /* The same kind of heading: its level and style written alike. */
    unsigned char mine[BREAK_HEADER], theirs[BREAK_HEADER];
    size_t mine_length = 0, theirs_length = 0;
    if (status == LITRYN_OK && found)
    {
        litryn_authored_handle other = litryn_authored_handle_null();
        size_t index = 0;
        status = flow_child(r->result, flow, end - 1, &other, &index, &work);
        litryn_authored_node_info info;
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(other))
        {
            status = litryn_authored_result_node(r->result, other, &info);
            ++work.authored_records_inspected;
            if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count)
            {
                status =
                    litryn_authored_result_child(r->result, other, info.child_count - 1, &other);
            }
        }
        if (status == LITRYN_OK)
        {
            status = heading_header(r, w->handles[c], mine, &mine_length, &work);
        }
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(other))
        {
            status = heading_header(r, other, theirs, &theirs_length, &work);
        }
        found = mine_length && mine_length == theirs_length && !memcmp(mine, theirs, mine_length);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    const size_t heading_end = heading.whole.start + heading.whole.length;
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0, post = 0;
    unsigned char lines[2][4];
    if (found)
    {
        edits[edit_count++] = (litryn_authored_plan_edit){
            before.interior_end, heading.interior_start - before.interior_end, NULL, 0};
        post = at - edits[0].delete_length;
    }
    else
    {
        size_t lead = 0, trail = 0;
        status = heading_separation(r, heading.whole.start, heading_end, &lead, &trail, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const unsigned char *separator;
        size_t width;
        litryn_edit_single_line_ending_bytes(ending, &separator, &width);
        for (size_t i = 0; i < 2; ++i)
        {
            memcpy(lines[0] + i * width, separator, width);
            memcpy(lines[1] + i * width, separator, width);
        }
        edits[edit_count++] = (litryn_authored_plan_edit){
            heading.whole.start, heading.interior_start - heading.whole.start, lines[0],
            lead * width};
        edits[edit_count++] = (litryn_authored_plan_edit){
            heading.interior_end, heading_end - heading.interior_end, lines[1], trail * width};
        post = at - edits[0].delete_length + edits[0].insert_length;
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status =
        litryn_edit_join_inline_check(r->source, r->syntax, edits, edit_count, &work, &capability);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, edit_count, edits[0].start,
        edits[edit_count - 1].start + edits[edit_count - 1].delete_length, post, 0,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

/* Whether an empty paragraph's marker (`\\blankline{}`, alone or in a Paragraph of its own) of
 * `flow` starts at `at`: *end is its end, else 0. */
static litryn_result flow_marker(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle flow, size_t at, size_t *end,
                                 litryn_authored_edit_measurement *work)
{
    *end = 0;
    litryn_authored_handle child = litryn_authored_handle_null();
    size_t index = 0;
    litryn_result status = flow_child(r->result, flow, at, &child, &index, work);
    litryn_authored_node_info info = {0};
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(child))
    {
        status = litryn_authored_result_node(r->result, child, &info);
        ++work->authored_records_inspected;
    }
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count == 1)
    {
        status = litryn_authored_result_child(r->result, child, 0, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &info);
            ++work->authored_records_inspected;
        }
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        info.child_count || info.entry_count)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(r->result, child, &construct);
    ++work->authored_records_inspected;
    litryn_authored_origin whole = {0};
    if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_BLANKLINE)
    {
        status = litryn_edit_node_whole(r->result, child, &whole);
        if (status == LITRYN_OK && !whole.source_entry && whole.start == at)
        {
            *end = whole.start + whole.length;
        }
    }
    return status;
}

/* The first space or tab written in [from, to), or 0. */
static litryn_result block_seam_space(const litryn_authored_text_edit_request *r, size_t from,
                                      size_t to, unsigned char *out,
                                      litryn_authored_edit_measurement *work)
{
    *out = 0;
    for (size_t at = from; at < to; ++at)
    {
        unsigned char byte;
        const litryn_result status = flow_byte(r, at, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == ' ' || byte == '\t')
        {
            *out = byte;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* The line endings in [from, to). */
static litryn_result block_lines(const litryn_authored_text_edit_request *r, size_t from, size_t to,
                                 size_t *out, litryn_authored_edit_measurement *work)
{
    *out = 0;
    for (size_t at = from; at < to; ++at)
    {
        unsigned char byte, next = 0;
        litryn_result status = flow_byte(r, at, &byte, work);
        if (status == LITRYN_OK && byte == '\r' && at + 1 < to)
        {
            status = flow_byte(r, at + 1, &next, work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\n' || (byte == '\r' && next != '\n'))
        {
            ++*out;
        }
    }
    return LITRYN_OK;
}

/* The paragraph after a list, its source [run_start, run_end) in `flow`, joins the list's last
 * item (Backspace at its start, Delete at the item's end), as Word joins a paragraph to the
 * paragraph before: the seam goes and the item's and list's closings move to the paragraph's end;
 * a list with the same header right after the paragraph joins this one there, its items following
 * (`\list{\item{A}}⏎⏎B⏎⏎\list{\item{C}}` → `\list{\item{AB}⏎\item{C}}`), the inverse of making
 * an item a paragraph. */
static litryn_result
list_paragraph_join(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending,
                    litryn_authored_handle flow, const break_step *list,
                    litryn_authored_handle call, size_t run_start, size_t run_end, bool forward,
                    size_t at, litryn_authored_edit_measurement work, bool *out_applies,
                    litryn_authored_text_edit_plan **out_plan,
                    litryn_authored_edit_disposition *out_disposition,
                    litryn_authored_edit_capability *out_capability,
                    litryn_authored_edit_measurement *out_measurement)
{
    const size_t list_end = list->whole.start + list->whole.length;
    /* The list's last item. */
    size_t last_end = list->interior_end;
    litryn_result status = LITRYN_OK;
    for (; last_end > list->interior_start; --last_end)
    {
        unsigned char byte;
        status = flow_byte(r, last_end - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    litryn_authored_handle items = litryn_authored_handle_null();
    if (status == LITRYN_OK)
    {
        status = join_body(r->result, call, &items, &work);
    }
    break_step item = {0};
    bool found = false;
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(items) &&
        last_end > list->interior_start)
    {
        status = join_sibling(r, scope, items, SIZE_MAX, last_end, LITRYN_AUTHORED_CORE_ITEM, &item,
                              NULL, &found, &work);
    }
    if (status != LITRYN_OK || !found)
    {
        return status;
    }
    /* Only the item's text before Delete's caret, only spaces before Backspace's. */
    size_t body = run_start, end = run_end;
    for (; status == LITRYN_OK && body < run_end; ++body)
    {
        unsigned char byte;
        status = flow_byte(r, body, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    for (; status == LITRYN_OK && end > body; --end)
    {
        unsigned char byte;
        status = flow_byte(r, end - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    bool blank = false;
    if (status == LITRYN_OK)
    {
        status = forward ? flow_blank(r, at, item.interior_end, &blank, &work)
                         : flow_blank(r, run_start, at, &blank, &work);
    }
    if (status != LITRYN_OK || !blank || body == end)
    {
        return status;
    }
    unsigned char kept = 0;
    status = block_seam_space(r, run_start, body, &kept, &work);
    /* A list of the same header after the paragraph: its items follow this list's. */
    size_t next = end;
    for (; status == LITRYN_OK && next < r->expected_length; ++next)
    {
        unsigned char byte;
        status = flow_byte(r, next, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    break_step following = {0};
    litryn_authored_handle following_call = litryn_authored_handle_null();
    bool merge = false;
    if (status == LITRYN_OK && next < r->expected_length)
    {
        status = join_sibling(r, scope, flow, next, SIZE_MAX, LITRYN_AUTHORED_CORE_LIST, &following,
                              &following_call, &merge, &work);
    }
    const size_t header = list->interior_start - list->whole.start;
    unsigned char mine[BREAK_HEADER], theirs[BREAK_HEADER];
    if (status == LITRYN_OK && merge)
    {
        merge =
            header <= BREAK_HEADER && following.interior_start - following.whole.start == header;
        if (merge)
        {
            status = litryn_source_copy(r->source, r->expected_revision, list->whole.start, header,
                                        mine);
        }
        if (status == LITRYN_OK && merge)
        {
            status = litryn_source_copy(r->source, r->expected_revision, following.whole.start,
                                        header, theirs);
        }
        work.source_bytes_copied += merge ? 2 * header : 0;
        merge = status == LITRYN_OK && merge && !memcmp(mine, theirs, header);
    }
    size_t first_item = 0;
    if (status == LITRYN_OK && merge)
    {
        first_item = following.interior_start;
        for (; first_item < following.interior_end; ++first_item)
        {
            unsigned char byte;
            status = flow_byte(r, first_item, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        merge = status == LITRYN_OK && first_item < following.interior_end;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* The bytes the paragraph's end gets: the closings it moves, or the item's closing and the
     * line break before the next list's first item (its own leading whitespace when that holds
     * one). */
    const size_t item_closing = item.whole.start + item.whole.length - item.interior_end;
    const size_t closing = list_end - item.interior_end;
    unsigned char tail[2 * BREAK_HEADER + 8];
    size_t tail_length = 0;
    if (merge)
    {
        size_t lines = 0;
        status = block_lines(r, following.interior_start, first_item, &lines, &work);
        const size_t lead = first_item - following.interior_start;
        if (status != LITRYN_OK || item_closing > BREAK_HEADER || lead > BREAK_HEADER)
        {
            return status;
        }
        status = litryn_source_copy(r->source, r->expected_revision, item.interior_end,
                                    item_closing, tail);
        tail_length = item_closing;
        if (status == LITRYN_OK && lines)
        {
            status = litryn_source_copy(r->source, r->expected_revision, following.interior_start,
                                        lead, tail + tail_length);
            tail_length += lead;
        }
        else if (status == LITRYN_OK)
        {
            const unsigned char *separator;
            size_t width;
            litryn_edit_single_line_ending_bytes(ending, &separator, &width);
            memcpy(tail + tail_length, separator, width);
            tail_length += width;
        }
    }
    else
    {
        if (closing > 2 * BREAK_HEADER)
        {
            return LITRYN_OK;
        }
        status =
            litryn_source_copy(r->source, r->expected_revision, item.interior_end, closing, tail);
        tail_length = closing;
    }
    work.source_bytes_copied += tail_length;
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    const litryn_authored_plan_edit edits[2] = {
        {item.interior_end, body - item.interior_end, &kept, kept ? 1u : 0u},
        {end, merge ? first_item - end : 0, tail, tail_length}};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_join_inline_check(r->source, r->syntax, edits, 2, &work, &capability);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    const size_t post = forward ? at : item.interior_end + (kept ? 1u : 0u);
    const litryn_authored_edit_affinity affinity =
        forward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, 2, edits[0].start, edits[1].start + edits[1].delete_length, post, 0, affinity,
        affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

/* Backspace at an item's text's start (EDITING "Enter in a heading or a list item"): the item
 * becomes a plain paragraph, as Word takes its bullet away. Its text stands where it is written;
 * the list closes before it and opens again after it, with its header copied, where items stand on
 * that side (`\list{\item{A}⏎\item{|B}⏎\item{C}}` → `\list{\item{A}}⏎⏎B⏎⏎\list{\item{C}}`). An item
 * of several paragraphs refuses. */
static litryn_result item_paragraph(litryn_allocator allocator,
                                    const litryn_authored_text_edit_request *r,
                                    litryn_authored_content_scope scope,
                                    litryn_authored_edit_line_ending ending,
                                    const break_walk_path *w, litryn_authored_edit_measurement work,
                                    bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                                    litryn_authored_edit_disposition *out_disposition,
                                    litryn_authored_edit_capability *out_capability,
                                    litryn_authored_edit_measurement *out_measurement)
{
    const break_step *box = &w->path[w->container], *outer = &w->path[w->list];
    const size_t box_end = box->whole.start + box->whole.length;
    const size_t list_end = outer->whole.start + outer->whole.length;
    *out_applies = true;
    bool ok = true;
    for (size_t i = 0; i < w->list; ++i)
    {
        ok = ok && w->path[i].core != LITRYN_AUTHORED_CORE_ITEM;
    }
    litryn_authored_handle body = litryn_authored_handle_null();
    litryn_result status = join_body(r->result, w->handles[w->container], &body, &work);
    litryn_authored_node_info info = {0};
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(body))
    {
        status = litryn_authored_result_node(r->result, body, &info);
        ++work.authored_records_inspected;
    }
    for (size_t c = 0; status == LITRYN_OK && ok && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_node_info held;
        status = litryn_authored_result_child(r->result, body, c, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &held);
            ++work.authored_records_inspected;
        }
        ok = status == LITRYN_OK && held.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    }
    /* The spaces before and after the item, back to its siblings or the list's braces. */
    size_t gap_start = box->whole.start, next_start = box_end;
    for (; status == LITRYN_OK && gap_start > outer->interior_start; --gap_start)
    {
        unsigned char byte;
        status = flow_byte(r, gap_start - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    for (; status == LITRYN_OK && next_start < outer->interior_end; ++next_start)
    {
        unsigned char byte;
        status = flow_byte(r, next_start, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    const bool first = gap_start == outer->interior_start, last = next_start == outer->interior_end;
    bool header = true, closing = true;
    if (status == LITRYN_OK && !last)
    {
        status = break_header(r, outer->whole.start, outer->interior_start, &header, &work);
    }
    if (status == LITRYN_OK && !first)
    {
        status = break_header(r, outer->interior_end, list_end, &closing, &work);
    }
    size_t indent_start = outer->whole.start;
    if (status == LITRYN_OK)
    {
        status = break_indent(r, outer->whole.start, &indent_start, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (!ok || !header || !closing)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY, work,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }
    const unsigned char *separator;
    size_t width;
    litryn_edit_single_line_ending_bytes(ending, &separator, &width);
    const size_t indent = outer->whole.start - indent_start;
    unsigned char before[2 * BREAK_HEADER + 8], after[2 * BREAK_HEADER + 8];
    size_t before_length = 0, after_length = 0;
    if (!first)
    {
        /* The list closes before the text, which starts a line of its own after a blank one; the
         * last item's text takes the list's closing with the spaces written before it, which a
         * second Backspace gives back. */
        const size_t from =
            last && list_end - box_end <= BREAK_HEADER ? box_end : outer->interior_end;
        const size_t n = list_end - from;
        status = litryn_source_copy(r->source, r->expected_revision, from, n, before);
        before_length = n;
        for (int k = 0; k < 2; ++k)
        {
            memcpy(before + before_length, separator, width);
            before_length += width;
        }
        if (status == LITRYN_OK && indent)
        {
            status = litryn_source_copy(r->source, r->expected_revision, indent_start, indent,
                                        before + before_length);
            before_length += indent;
        }
    }
    if (status == LITRYN_OK && !last)
    {
        for (int k = 0; k < 2; ++k)
        {
            memcpy(after + after_length, separator, width);
            after_length += width;
        }
        if (indent)
        {
            status = litryn_source_copy(r->source, r->expected_revision, indent_start, indent,
                                        after + after_length);
            after_length += indent;
        }
        const size_t n = outer->interior_start - outer->whole.start;
        if (status == LITRYN_OK)
        {
            status = litryn_source_copy(r->source, r->expected_revision, outer->whole.start, n,
                                        after + after_length);
        }
        after_length += n;
    }
    work.source_bytes_copied += before_length + after_length;
    if (status != LITRYN_OK)
    {
        return status;
    }
    const litryn_authored_plan_edit edits[2] = {
        {first ? outer->whole.start : gap_start,
         box->interior_start - (first ? outer->whole.start : gap_start), before, before_length},
        {box->interior_end, (last ? list_end : next_start) - box->interior_end, after,
         after_length}};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_join_inline_check(r->source, r->syntax, edits, 2, &work, &capability);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, 2, edits[0].start, edits[1].start + edits[1].delete_length,
        edits[0].start + before_length, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
        out_measurement);
}

/* Backspace on an empty paragraph after a list, or Delete on one before a list (EDITING "Enter in a
 * heading or a list item"): the paragraph goes, and between two lists of the same header the lists
 * become one, the inverse of Enter on an empty item, as Word's list goes on past a removed
 * paragraph. Backspace leaves the caret at the earlier list's last item's end, Delete at the later
 * one's first item's start. */
static litryn_result marker_list_merge(litryn_allocator allocator,
                                       const litryn_authored_text_edit_request *r,
                                       litryn_authored_content_scope scope,
                                       litryn_authored_edit_line_ending ending, bool forward,
                                       bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin marker;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &marker);
    ++work.authored_records_inspected;
    size_t end = 0;
    if (status == LITRYN_OK && !marker.source_entry)
    {
        status = flow_marker(r, scope.content, marker.start, &end, &work);
    }
    if (status != LITRYN_OK || !end)
    {
        return status;
    }
    size_t before = marker.start, after = end;
    for (; status == LITRYN_OK && before > 0; --before)
    {
        unsigned char byte;
        status = flow_byte(r, before - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    for (; status == LITRYN_OK && after < r->expected_length; ++after)
    {
        unsigned char byte;
        status = flow_byte(r, after, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    break_step lists[2] = {{0}};
    litryn_authored_handle calls[2] = {litryn_authored_handle_null(),
                                       litryn_authored_handle_null()};
    bool found[2] = {false, false};
    if (status == LITRYN_OK && before > 0)
    {
        status = join_sibling(r, scope, scope.content, SIZE_MAX, before, LITRYN_AUTHORED_CORE_LIST,
                              &lists[0], &calls[0], &found[0], &work);
    }
    if (status == LITRYN_OK && after < r->expected_length)
    {
        status = join_sibling(r, scope, scope.content, after, SIZE_MAX, LITRYN_AUTHORED_CORE_LIST,
                              &lists[1], &calls[1], &found[1], &work);
    }
    if (status != LITRYN_OK || !found[forward ? 1 : 0])
    {
        return status;
    }
    /* Both lists of the same header: they become one. */
    bool merge = found[0] && found[1];
    const size_t header = lists[0].interior_start - lists[0].whole.start;
    unsigned char mine[BREAK_HEADER], theirs[BREAK_HEADER];
    merge =
        merge && header <= BREAK_HEADER && lists[1].interior_start - lists[1].whole.start == header;
    if (merge)
    {
        status =
            litryn_source_copy(r->source, r->expected_revision, lists[0].whole.start, header, mine);
        if (status == LITRYN_OK)
        {
            status = litryn_source_copy(r->source, r->expected_revision, lists[1].whole.start,
                                        header, theirs);
        }
        work.source_bytes_copied += 2 * header;
        merge = status == LITRYN_OK && !memcmp(mine, theirs, header);
    }
    /* The earlier list's last item's end and the later one's first item's start. */
    size_t last = lists[0].interior_end, first = lists[1].interior_start;
    for (; status == LITRYN_OK && found[0] && last > lists[0].interior_start; --last)
    {
        unsigned char byte;
        status = flow_byte(r, last - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    for (; status == LITRYN_OK && found[1] && first < lists[1].interior_end; ++first)
    {
        unsigned char byte;
        status = flow_byte(r, first, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    litryn_authored_handle items = litryn_authored_handle_null();
    break_step item = {0};
    bool ok = false;
    if (status == LITRYN_OK && found[1] && first < lists[1].interior_end)
    {
        status = join_body(r->result, calls[1], &items, &work);
    }
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(items))
    {
        status = join_sibling(r, scope, items, first, SIZE_MAX, LITRYN_AUTHORED_CORE_ITEM, &item,
                              NULL, &ok, &work);
    }
    if (status != LITRYN_OK || (found[0] && last == lists[0].interior_start) ||
        ((merge || forward) && !ok))
    {
        return status;
    }
    /* Backspace's caret: at the end of the earlier list's last item's text, inside the item. */
    size_t text_end = last;
    if (!forward && found[0])
    {
        litryn_authored_handle earlier = litryn_authored_handle_null();
        break_step tail = {0};
        bool tail_found = false;
        status = join_body(r->result, calls[0], &earlier, &work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(earlier))
        {
            status = join_sibling(r, scope, earlier, SIZE_MAX, last, LITRYN_AUTHORED_CORE_ITEM,
                                  &tail, NULL, &tail_found, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        for (text_end = tail_found ? tail.interior_end : last;
             status == LITRYN_OK && tail_found && text_end > tail.interior_start; --text_end)
        {
            unsigned char byte;
            status = flow_byte(r, text_end - 1, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    unsigned char lead[BREAK_HEADER];
    litryn_authored_plan_edit edit = {0};
    size_t post = 0;
    if (merge)
    {
        /* Between the items: the later list's whitespace before its first item when it holds a
         * line ending, else one. */
        size_t lead_length = first - lists[1].interior_start, lines = 0;
        status = block_lines(r, lists[1].interior_start, first, &lines, &work);
        if (status == LITRYN_OK && lines && lead_length <= BREAK_HEADER)
        {
            status = litryn_source_copy(r->source, r->expected_revision, lists[1].interior_start,
                                        lead_length, lead);
            work.source_bytes_copied += lead_length;
        }
        else if (status == LITRYN_OK)
        {
            const unsigned char *separator;
            litryn_edit_single_line_ending_bytes(ending, &separator, &lead_length);
            memcpy(lead, separator, lead_length);
        }
        edit = (litryn_authored_plan_edit){last, first - last, lead, lead_length};
        post = forward ? last + lead_length + (item.interior_start - first) : text_end;
    }
    else
    {
        /* The paragraph goes with the whitespace up to what follows it, or from the list's end
         * where the story ends there. */
        unsigned char byte = '}';
        if (after < r->expected_length)
        {
            status = flow_byte(r, after, &byte, &work);
        }
        const size_t list_end = lists[0].whole.start + lists[0].whole.length;
        edit = byte == '}' && found[0]
                   ? (litryn_authored_plan_edit){list_end, end - list_end, NULL, 0}
                   : (litryn_authored_plan_edit){marker.start, after - marker.start, NULL, 0};
        post = forward ? item.interior_start - edit.delete_length : text_end;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out_applies = true;
    const litryn_authored_edit_affinity affinity =
        forward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    if (work.authored_records_inspected > scope.records ||
        work.context_bytes_inspected > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        &edit, 1, edit.start, edit.start + edit.delete_length, post, 0, affinity, affinity,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

/* Delete at the end of an ordinary paragraph's text before a heading or a list (EDITING "Joins"):
 * the heading's text, or the list's first item's, joins this paragraph, as Word joins the next
 * paragraph, this one's style kept. The heading goes, or the item leaves its list, which opens
 * again with its header before the items after it; the line endings that set text after it apart
 * are written. */
static litryn_result
paragraph_next_join(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
                    litryn_authored_content_scope scope, litryn_authored_edit_line_ending ending,
                    break_walk_path *w, size_t at, litryn_authored_edit_measurement work,
                    bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                    litryn_authored_edit_disposition *out_disposition,
                    litryn_authored_edit_capability *out_capability,
                    litryn_authored_edit_measurement *out_measurement)
{
    /* The paragraph's flow: above the scopes the text is in. */
    size_t q = w->depth;
    while (q > 0 && (w->path[q - 1].kind == LITRYN_AUTHORED_STRONG ||
                     w->path[q - 1].kind == LITRYN_AUTHORED_EMPHASIS ||
                     w->path[q - 1].kind == LITRYN_AUTHORED_STRIKE ||
                     w->path[q - 1].kind == LITRYN_AUTHORED_UNDERLINE ||
                     w->path[q - 1].core == LITRYN_AUTHORED_CORE_STYLE))
    {
        --q;
    }
    const bool held = q && w->path[q - 1].kind == LITRYN_AUTHORED_PARAGRAPH;
    litryn_authored_handle flow = litryn_authored_handle_null();
    litryn_result status = join_flow(r->result, w, held ? q - 1 : q, scope, &flow, &work);
    size_t run_start = 0, run_end = 0;
    bool ok = false;
    if (status == LITRYN_OK)
    {
        status = join_run(r, flow, at, &run_start, &run_end, &ok, &work);
    }
    if (status == LITRYN_OK && ok)
    {
        status = join_edge(r, scope, w, q, run_end, at, false, &ok, &work);
    }
    size_t next = run_end;
    for (; status == LITRYN_OK && ok && next < r->expected_length; ++next)
    {
        unsigned char byte;
        status = flow_byte(r, next, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    if (status != LITRYN_OK || !ok || next == r->expected_length)
    {
        return status;
    }
    break_step block = {0};
    litryn_authored_handle call = litryn_authored_handle_null();
    bool found = false, list = false;
    status = join_sibling(r, scope, flow, next, SIZE_MAX, LITRYN_AUTHORED_CORE_HEADING, &block,
                          &call, &found, &work);
    if (status == LITRYN_OK && !found)
    {
        status = join_sibling(r, scope, flow, next, SIZE_MAX, LITRYN_AUTHORED_CORE_LIST, &block,
                              &call, &found, &work);
        list = found;
    }
    if (status != LITRYN_OK || !found)
    {
        return status;
    }
    const size_t block_end = block.whole.start + block.whole.length;
    /* The text that joins: the heading's, or the list's first item's. */
    break_step item = block;
    size_t rest = SIZE_MAX; /* The list's next item's start, if any. */
    if (list)
    {
        litryn_authored_handle items = litryn_authored_handle_null();
        status = join_body(r->result, call, &items, &work);
        size_t first = block.interior_start;
        for (; status == LITRYN_OK && first < block.interior_end; ++first)
        {
            unsigned char byte;
            status = flow_byte(r, first, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        found = false;
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(items) &&
            first < block.interior_end)
        {
            status = join_sibling(r, scope, items, first, SIZE_MAX, LITRYN_AUTHORED_CORE_ITEM,
                                  &item, NULL, &found, &work);
        }
        rest = item.whole.start + item.whole.length;
        for (; status == LITRYN_OK && found && rest < block.interior_end; ++rest)
        {
            unsigned char byte;
            status = flow_byte(r, rest, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        if (status != LITRYN_OK || !found)
        {
            return status;
        }
        rest = rest < block.interior_end ? rest : SIZE_MAX;
    }
    /* The item's or heading's text must be one paragraph of text. */
    bool blank = false;
    status = flow_blank(r, item.interior_start, item.interior_end, &blank, &work);
    size_t lead = 0, trail = 0;
    if (status == LITRYN_OK)
    {
        status = heading_separation(r, block.whole.start, block_end, &lead, &trail, &work);
    }
    unsigned char kept = 0;
    if (status == LITRYN_OK)
    {
        status = block_seam_space(r, at, next, &kept, &work);
    }
    if (status != LITRYN_OK || blank)
    {
        return status;
    }
    *out_applies = true;
    const unsigned char *separator;
    size_t width;
    litryn_edit_single_line_ending_bytes(ending, &separator, &width);
    const size_t header = block.interior_start - block.whole.start;
    unsigned char tail[2 * 2 + BREAK_HEADER];
    size_t tail_length = 0;
    const size_t lines = rest != SIZE_MAX ? 2 : trail;
    for (size_t i = 0; i < lines; ++i)
    {
        memcpy(tail + tail_length, separator, width);
        tail_length += width;
    }
    if (rest != SIZE_MAX)
    {
        if (header > BREAK_HEADER)
        {
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                           work, out_plan, out_disposition, out_capability,
                                           out_measurement);
        }
        status = litryn_source_copy(r->source, r->expected_revision, block.whole.start, header,
                                    tail + tail_length);
        tail_length += header;
        work.source_bytes_copied += header;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    const litryn_authored_plan_edit edits[2] = {
        {at, item.interior_start - at, &kept, kept ? 1u : 0u},
        {item.interior_end, (rest != SIZE_MAX ? rest : block_end) - item.interior_end, tail,
         tail_length}};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = litryn_edit_join_inline_check(r->source, r->syntax, edits, 2, &work, &capability);
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, 2, edits[0].start, edits[1].start + edits[1].delete_length, at, 0,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

litryn_result litryn_authored_container_join_plan(litryn_allocator allocator,
                                                  const litryn_authored_text_edit_request *r,
                                                  litryn_authored_content_scope scope,
                                                  litryn_authored_edit_line_ending ending,
                                                  bool forward, bool *out_applies,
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
    *out_applies = false;
    const size_t at = r->selection.start;
    const bool gap = r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    if (r->selection.length)
    {
        return LITRYN_OK;
    }
    if (r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        return marker_list_merge(allocator, r, scope, ending, forward, out_applies, out_plan,
                                 out_disposition, out_capability, out_measurement);
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry ||
        (!gap && (at < a.start || at > a.start + a.length)))
    {
        return status;
    }
    if (!gap)
    {
        /* Only at the Text's first or last character, past its spaces. */
        bool edge = false;
        status = forward ? flow_blank(r, at, a.start + a.length, &edge, &work)
                         : flow_blank(r, a.start, at, &edge, &work);
        if (status != LITRYN_OK || !edge)
        {
            return status;
        }
    }
    break_walk_path w;
    status = break_walk(r, scope, gap ? at : a.start, gap, false, &w, &work);
    if (status != LITRYN_OK || !w.found)
    {
        return status;
    }
    /* What joins: an item to the item after it (Delete), the paragraph after a list to its last
     * item, or the ordinary paragraph after a heading to the heading. Backspace at an item's start
     * makes it a paragraph, and on an empty item ends the list there. */
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0, post = 0, closer_start = 0, closer_length = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    bool ok = false;
    const bool item = w.container != SIZE_MAX &&
                      w.path[w.container].core == LITRYN_AUTHORED_CORE_ITEM && w.list != SIZE_MAX &&
                      w.list < w.container;
    if (item)
    {
        const break_step *box = &w.path[w.container], *outer = &w.path[w.list];
        const size_t box_end = box->whole.start + box->whole.length;
        if (gap && !forward)
        {
            /* An empty item ends the list there, as Enter on it does. */
            return litryn_authored_container_break_plan(allocator, r, scope, ending, out_applies,
                                                        out_plan, out_disposition, out_capability,
                                                        out_measurement);
        }
        bool nested = false;
        for (size_t i = 0; i < w.list; ++i)
        {
            nested = nested || w.path[i].core == LITRYN_AUTHORED_CORE_ITEM;
        }
        if (!forward)
        {
            status =
                join_edge(r, scope, &w, w.container + 1, box->interior_start, at, true, &ok, &work);
            if (status != LITRYN_OK || !ok)
            {
                return status;
            }
            if (!nested)
            {
                return item_paragraph(allocator, r, scope, ending, &w, work, out_applies, out_plan,
                                      out_disposition, out_capability, out_measurement);
            }
        }
        litryn_authored_handle items;
        status = join_body(r->result, w.handles[w.list], &items, &work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(items))
        {
            return status;
        }
        /* The spaces between this item and its sibling on the key's side. */
        size_t edge = forward ? box_end : box->whole.start;
        for (; status == LITRYN_OK &&
               (forward ? edge < outer->interior_end : edge > outer->interior_start);
             forward ? ++edge : --edge)
        {
            unsigned char byte;
            status = flow_byte(r, forward ? edge : edge - 1, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        if (status == LITRYN_OK && !forward)
        {
            /* An item of a nested list joins the item before it, staying in its list. */
            break_step sibling;
            bool found = false;
            if (edge > outer->interior_start)
            {
                status = join_sibling(r, scope, items, SIZE_MAX, edge, LITRYN_AUTHORED_CORE_ITEM,
                                      &sibling, NULL, &found, &work);
            }
            if (status != LITRYN_OK || !found)
            {
                return status;
            }
            edits[edit_count++] = (litryn_authored_plan_edit){
                sibling.interior_end, box->interior_start - sibling.interior_end, NULL, 0};
            post = at - edits[0].delete_length;
            goto planned;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        /* Delete at the item's text's end: the next item's text continues this one's, its header
         * and the closing between going (an empty item goes whole, the next taking its place); at
         * the last item, the list's paragraph after it. Backspace at a nested item's start joins
         * the item before. */
        if (!gap)
        {
            status =
                join_edge(r, scope, &w, w.container + 1, box->interior_end, at, false, &ok, &work);
            if (status != LITRYN_OK || !ok)
            {
                return status;
            }
        }
        if (edge == outer->interior_end)
        {
            /* The ordinary paragraph after the list, past the whitespace after it. */
            const size_t up = w.list && w.path[w.list - 1].kind == LITRYN_AUTHORED_PARAGRAPH
                                  ? w.list - 1
                                  : w.list;
            litryn_authored_handle flow = litryn_authored_handle_null();
            status = join_flow(r->result, &w, up, scope, &flow, &work);
            size_t next = outer->whole.start + outer->whole.length;
            for (; status == LITRYN_OK && next < r->expected_length; ++next)
            {
                unsigned char byte;
                status = flow_byte(r, next, &byte, &work);
                if (status != LITRYN_OK || !flow_space(byte))
                {
                    break;
                }
            }
            if (status != LITRYN_OK || next == r->expected_length)
            {
                return status;
            }
            /* An empty paragraph after the list: it goes with the whitespace after it. */
            size_t marker_end = 0;
            status = flow_marker(r, flow, next, &marker_end, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (marker_end)
            {
                size_t to = marker_end;
                for (; status == LITRYN_OK && to < r->expected_length; ++to)
                {
                    unsigned char byte;
                    status = flow_byte(r, to, &byte, &work);
                    if (status != LITRYN_OK || !flow_space(byte))
                    {
                        break;
                    }
                }
                bool closing = to == r->expected_length;
                if (status == LITRYN_OK && !closing)
                {
                    unsigned char byte;
                    status = flow_byte(r, to, &byte, &work);
                    closing = byte == '}';
                }
                const size_t list_end = outer->whole.start + outer->whole.length;
                edits[edit_count++] =
                    closing ? (litryn_authored_plan_edit){list_end, marker_end - list_end, NULL, 0}
                            : (litryn_authored_plan_edit){next, to - next, NULL, 0};
                post = at;
                affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                goto planned;
            }
            size_t run_start = 0, run_end = 0;
            status = join_run(r, flow, next, &run_start, &run_end, &ok, &work);
            if (status != LITRYN_OK || !ok || run_end <= next)
            {
                return status;
            }
            return list_paragraph_join(allocator, r, scope, ending, flow, outer, w.handles[w.list],
                                       run_start, run_end, true, at, work, out_applies, out_plan,
                                       out_disposition, out_capability, out_measurement);
        }
        break_step sibling;
        bool found = false;
        status = join_sibling(r, scope, items, edge, edge, LITRYN_AUTHORED_CORE_ITEM, &sibling,
                              NULL, &found, &work);
        if (status != LITRYN_OK || !found)
        {
            return status;
        }
        if (gap)
        {
            edits[edit_count++] =
                (litryn_authored_plan_edit){box->whole.start, edge - box->whole.start, NULL, 0};
            post = sibling.interior_start - (edge - box->whole.start);
        }
        else
        {
            edits[edit_count++] = (litryn_authored_plan_edit){
                box->interior_end, sibling.interior_start - box->interior_end, NULL, 0};
            post = at;
            affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
        }
    }
    else if (!gap)
    {
        /* A heading and the ordinary paragraph after it, from the heading's text's end (Delete)
         * or the paragraph's text's start (Backspace). */
        break_step heading = {0};
        litryn_authored_handle flow = litryn_authored_handle_null();
        size_t run_start = 0, run_end = 0;
        bool found = false;
        if (forward)
        {
            const size_t c = w.container;
            if (c == SIZE_MAX)
            {
                return paragraph_next_join(allocator, r, scope, ending, &w, at, work, out_applies,
                                           out_plan, out_disposition, out_capability,
                                           out_measurement);
            }
            if (w.path[c].core != LITRYN_AUTHORED_CORE_HEADING || a.start + a.length != at)
            {
                return LITRYN_OK;
            }
            heading = w.path[c];
            status = join_edge(r, scope, &w, c + 1, heading.interior_end, at, false, &ok, &work);
            /* The heading's flow: past a story's Paragraph holding it alone. */
            const size_t up = c && w.path[c - 1].kind == LITRYN_AUTHORED_PARAGRAPH ? c - 1 : c;
            if (status == LITRYN_OK && ok)
            {
                status = join_flow(r->result, &w, up, scope, &flow, &work);
            }
            size_t next = heading.whole.start + heading.whole.length;
            for (; status == LITRYN_OK && ok && next < r->expected_length; ++next)
            {
                unsigned char byte;
                status = flow_byte(r, next, &byte, &work);
                if (status != LITRYN_OK || !flow_space(byte))
                {
                    break;
                }
            }
            if (status != LITRYN_OK || !ok || next == r->expected_length)
            {
                return status;
            }
            /* A heading after it: its text joins this one's, as Word joins the next paragraph,
             * this heading's options kept. */
            break_step following = {0};
            status = join_sibling(r, scope, flow, next, SIZE_MAX, LITRYN_AUTHORED_CORE_HEADING,
                                  &following, NULL, &found, &work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (found)
            {
                edits[edit_count++] = (litryn_authored_plan_edit){
                    heading.interior_end, following.interior_start - heading.interior_end, NULL, 0};
                post = at;
                affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                goto planned;
            }
            status = join_run(r, flow, next, &run_start, &run_end, &found, &work);
            if (status == LITRYN_OK && found && run_start < next)
            {
                status = flow_blank(r, run_start, next, &found, &work);
            }
        }
        else
        {
            /* The paragraph's flow: above the scopes the text is in. */
            size_t q = w.depth;
            while (q > 0 && (w.path[q - 1].kind == LITRYN_AUTHORED_STRONG ||
                             w.path[q - 1].kind == LITRYN_AUTHORED_EMPHASIS ||
                             w.path[q - 1].kind == LITRYN_AUTHORED_STRIKE ||
                             w.path[q - 1].kind == LITRYN_AUTHORED_UNDERLINE ||
                             w.path[q - 1].core == LITRYN_AUTHORED_CORE_STYLE))
            {
                --q;
            }
            if (w.container != SIZE_MAX)
            {
                if (w.path[w.container].core != LITRYN_AUTHORED_CORE_HEADING)
                {
                    return LITRYN_OK;
                }
                return heading_start_join(allocator, r, scope, ending, &w, at, work, out_applies,
                                          out_plan, out_disposition, out_capability,
                                          out_measurement);
            }
            const bool held = q && w.path[q - 1].kind == LITRYN_AUTHORED_PARAGRAPH;
            status = join_flow(r->result, &w, held ? q - 1 : q, scope, &flow, &work);
            if (status == LITRYN_OK)
            {
                status = join_run(r, flow, at, &run_start, &run_end, &ok, &work);
            }
            if (status == LITRYN_OK && ok)
            {
                status = join_edge(r, scope, &w, q, run_start, at, true, &ok, &work);
            }
            size_t end = run_start;
            for (; status == LITRYN_OK && ok && end > 0; --end)
            {
                unsigned char byte;
                status = flow_byte(r, end - 1, &byte, &work);
                if (status != LITRYN_OK || !flow_space(byte))
                {
                    break;
                }
            }
            if (status != LITRYN_OK || !ok || !end)
            {
                return status;
            }
            status = join_sibling(r, scope, flow, SIZE_MAX, end, LITRYN_AUTHORED_CORE_HEADING,
                                  &heading, NULL, &found, &work);
            if (status == LITRYN_OK && !found)
            {
                /* A list before: the paragraph joins its last item. */
                break_step list = {0};
                litryn_authored_handle call = litryn_authored_handle_null();
                status = join_sibling(r, scope, flow, SIZE_MAX, end, LITRYN_AUTHORED_CORE_LIST,
                                      &list, &call, &found, &work);
                if (status != LITRYN_OK || !found)
                {
                    return status;
                }
                return list_paragraph_join(
                    allocator, r, scope, ending, flow, &list, call, run_start, run_end, false, at,
                    work, out_applies, out_plan, out_disposition, out_capability, out_measurement);
            }
        }
        if (status != LITRYN_OK || !found)
        {
            return status;
        }
        /* The heading's closing moves to the paragraph's end, past its trailing spaces; the
         * separator and the paragraph's leading spaces go. */
        size_t body = run_start;
        for (; status == LITRYN_OK && body < run_end; ++body)
        {
            unsigned char byte;
            status = flow_byte(r, body, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        size_t end = run_end;
        for (; status == LITRYN_OK && end > run_start; --end)
        {
            unsigned char byte;
            status = flow_byte(r, end - 1, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        closer_start = heading.interior_end;
        closer_length = heading.whole.start + heading.whole.length - heading.interior_end;
        if (status != LITRYN_OK || closer_length > BREAK_HEADER)
        {
            return status;
        }
        edits[edit_count++] =
            (litryn_authored_plan_edit){heading.interior_end, body - heading.interior_end, NULL, 0};
        edits[edit_count++] = (litryn_authored_plan_edit){end, 0, NULL, closer_length};
        post = forward ? at : at - edits[0].delete_length;
        affinity = forward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
planned:
    if (status != LITRYN_OK || !edit_count)
    {
        return status;
    }
    *out_applies = true;
    unsigned char closer[BREAK_HEADER];
    if (closer_length)
    {
        status = litryn_source_copy(r->source, r->expected_revision, closer_start, closer_length,
                                    closer);
        work.source_bytes_copied += closer_length;
        edits[edit_count - 1].insert = closer;
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_join_inline_check(r->source, r->syntax, edits, edit_count, &work,
                                               &capability);
    }
    if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                work.text_fragments_inspected > scope.records ||
                                work.context_bytes_inspected > scope.bytes))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status != LITRYN_OK
                   ? status
                   : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                             out_capability, out_measurement);
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, edit_count, edits[0].start,
        edits[edit_count - 1].start + edits[edit_count - 1].delete_length, post, 0, affinity,
        affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

/* Joins across a \\block's or \\quote's edge (EDITING "Joins"), as Word joins a paragraph to one in
 * another style, the earlier paragraph's style kept: Backspace at the block's first text, or
 * Delete at the end of the text before it, joins that first paragraph to the text before it
 * (`T⏎\\quote{P1…}` → `TP1⏎⏎\\quote{…}`, its header written again before the paragraphs it keeps);
 * Backspace at the start of the text after it, or Delete at its last text's end, joins that text
 * into its last paragraph (its closing moves to the text's end). An empty paragraph there (its
 * marker) goes instead, the inverse of Enter. The text beside is an ordinary paragraph's, in the
 * same source paragraph as the block or the one beside it; one space or tab written at the seam is
 * kept. */
typedef struct
{
    litryn_authored_handle paragraph; /* The story Paragraph holding the child, or the Content. */
    size_t index;                     /* Its index there. */
    size_t paragraph_index;           /* The Paragraph's (or the child's) index in the Content. */
} block_place;

/* Whether `child` is Text of whitespace only. */
static litryn_result block_blank(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle child, bool *out,
                                 litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, child, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_TEXT)
    {
        return status;
    }
    litryn_authored_origin whole;
    status = litryn_edit_node_whole(r->result, child, &whole);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || whole.source_entry)
    {
        return status;
    }
    return flow_blank(r, whole.start, whole.start + whole.length, out, work);
}

/* The child beside `place` towards `forward`, past whitespace Text: in its Paragraph, else the
 * first or last child of the Paragraph past the separator beside it. Null when none. */
static litryn_result block_beside(const litryn_authored_text_edit_request *r,
                                  litryn_authored_content_scope scope, block_place place,
                                  bool forward, litryn_authored_handle *out, block_place *at,
                                  litryn_authored_edit_measurement *work)
{
    *out = litryn_authored_handle_null();
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, place.paragraph, &info);
    ++work->authored_records_inspected;
    size_t i = place.index;
    /* A child of the Content itself (a block standing alone) has no Paragraph to look in. */
    for (int across = litryn_authored_handle_equal(place.paragraph, scope.content);
         status == LITRYN_OK && across < 2; ++across)
    {
        while (status == LITRYN_OK && (forward ? i + 1 < info.child_count : i > 0))
        {
            i = forward ? i + 1 : i - 1;
            litryn_authored_handle child;
            bool blank = false;
            status = litryn_authored_result_child(r->result, place.paragraph, i, &child);
            if (status == LITRYN_OK)
            {
                status = block_blank(r, child, &blank, work);
            }
            if (status == LITRYN_OK && !blank)
            {
                *out = child;
                *at = (block_place){place.paragraph, i, place.paragraph_index};
                return LITRYN_OK;
            }
        }
        if (status != LITRYN_OK || across)
        {
            return status;
        }
        /* Past the blank line: the Paragraph beyond it in the story's Content (whose children are
         * its paragraphs), or a call standing alone there. */
        litryn_authored_node_info content;
        status = litryn_authored_result_node(r->result, scope.content, &content);
        ++work->authored_records_inspected;
        if (status != LITRYN_OK ||
            (forward ? place.paragraph_index + 1 >= content.child_count : !place.paragraph_index))
        {
            return status;
        }
        const size_t far = forward ? place.paragraph_index + 1 : place.paragraph_index - 1;
        status = litryn_authored_result_child(r->result, scope.content, far, &place.paragraph);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, place.paragraph, &info);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            *out = place.paragraph;
            *at = (block_place){scope.content, far, far};
            return LITRYN_OK;
        }
        place.paragraph_index = far;
        i = forward ? SIZE_MAX : info.child_count; /* Stepping onto the first or last child. */
    }
    return status;
}

/* Whether `call` is a complete \\block or \\quote with its body: *out its step. */
static litryn_result block_call(const litryn_authored_text_edit_request *r,
                                litryn_authored_content_scope scope, litryn_authored_handle call,
                                break_step *out, bool *ok, litryn_authored_edit_measurement *work)
{
    *ok = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, call, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION ||
        info.issue_count ||
        (info.flags & (LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE)))
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(r->result, call, &construct);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLOCK ||
        !construct.complete)
    {
        return status;
    }
    *out = (break_step){.core = construct.core_form, .kind = info.kind};
    status = litryn_edit_node_whole(r->result, call, &out->whole);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || out->whole.source_entry)
    {
        return status;
    }
    return break_interior(r, scope, call, out, ok, work);
}

/* Whether `call` (a Paragraph's child) is inline text a paragraph joins: Text or an inline call. */
static litryn_result block_inline(const litryn_authored_text_edit_request *r,
                                  litryn_authored_handle child, bool *ok,
                                  litryn_authored_edit_measurement *work)
{
    return join_inline(r->result, child, ok, work);
}

/* The first or last paragraph of a block's body: [*start, *end) its bytes past whitespace, *marker
 * whether it is an empty paragraph's marker, *other the start (first) or end (last) of the body's
 * next paragraph past the separator, SIZE_MAX when it is the body's only one. */
static litryn_result block_edge_paragraph(const litryn_authored_text_edit_request *r,
                                          const break_step *block, litryn_authored_handle call,
                                          bool last, size_t *start, size_t *end, bool *marker,
                                          size_t *other, bool *ok,
                                          litryn_authored_edit_measurement *work)
{
    *ok = false;
    *marker = false;
    *other = SIZE_MAX;
    litryn_authored_handle body;
    litryn_result status = join_body(r->result, call, &body, work);
    litryn_authored_node_info info;
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(body))
    {
        status = litryn_authored_result_node(r->result, body, &info);
        ++work->authored_records_inspected;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body) || !info.child_count)
    {
        return status;
    }
    *start = block->interior_start;
    *end = block->interior_end;
    for (; *start < *end; ++*start)
    {
        unsigned char byte;
        status = flow_byte(r, *start, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
    }
    for (; *end > *start; --*end)
    {
        unsigned char byte;
        status = flow_byte(r, *end - 1, &byte, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!flow_space(byte))
        {
            break;
        }
    }
    if (*start == *end)
    {
        return LITRYN_OK;
    }
    /* The separator nearest that edge, and the paragraph on that edge (a marker alone or text). */
    size_t count = 0;
    for (size_t k = 0; k < info.child_count; ++k)
    {
        const size_t c = last ? info.child_count - 1 - k : k;
        litryn_authored_handle child;
        litryn_authored_node_info held;
        litryn_authored_origin whole;
        status = litryn_authored_result_child(r->result, body, c, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &held);
            ++work->authored_records_inspected;
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &whole);
            ++work->authored_records_inspected;
        }
        if (status != LITRYN_OK || whole.source_entry)
        {
            return status;
        }
        if (held.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            if (held.flags || held.issue_count)
            {
                return status;
            }
            /* The next paragraph's edge, past the whitespace beyond the separator. */
            size_t at = last ? whole.start : whole.start + whole.length;
            for (; last ? at > block->interior_start : at < block->interior_end; last ? --at : ++at)
            {
                unsigned char byte;
                status = flow_byte(r, last ? at - 1 : at, &byte, work);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (!flow_space(byte))
                {
                    break;
                }
            }
            *other = at;
            /* This paragraph ends before the separator's whitespace (first) or starts past it. */
            size_t edge = last ? whole.start + whole.length : whole.start;
            for (; last ? edge < *end : edge > *start; last ? ++edge : --edge)
            {
                unsigned char byte;
                status = flow_byte(r, last ? edge : edge - 1, &byte, work);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (!flow_space(byte))
                {
                    break;
                }
            }
            if (last)
            {
                *start = edge;
            }
            else
            {
                *end = edge;
            }
            break;
        }
        bool blank = false;
        status = block_blank(r, child, &blank, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (blank)
        {
            continue;
        }
        bool fits = false;
        status = block_inline(r, child, &fits, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!fits && held.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, child, &construct);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK || construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE ||
                !construct.complete || held.child_count || held.entry_count)
            {
                return status;
            }
            *marker = true;
            fits = true;
        }
        if (!fits)
        {
            return status; /* A block-level call: no paragraph text there. */
        }
        ++count;
    }
    /* A marker is a paragraph alone. */
    *ok = count && (!*marker || count == 1);
    return status;
}

/* The end of the run of inline children from child `index` of `paragraph`: before the first
 * block-level child, else the Paragraph's end, past trailing whitespace. */
static litryn_result block_run_end(const litryn_authored_text_edit_request *r,
                                   litryn_authored_handle paragraph, size_t index, size_t *out,
                                   litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, paragraph, &info);
    ++work->authored_records_inspected;
    litryn_authored_origin whole;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_node_whole(r->result, paragraph, &whole);
        ++work->authored_records_inspected;
    }
    *out = whole.start + whole.length;
    for (size_t c = index; status == LITRYN_OK && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        bool fits = false;
        litryn_authored_origin held;
        status = format_child(r->result, paragraph, c, &child, &held, work);
        if (status == LITRYN_OK)
        {
            status = block_inline(r, child, &fits, work);
        }
        if (status == LITRYN_OK && !fits)
        {
            *out = held.start;
            break;
        }
    }
    for (; status == LITRYN_OK && *out > whole.start; --*out)
    {
        unsigned char byte;
        status = flow_byte(r, *out - 1, &byte, work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    return status;
}

litryn_result litryn_authored_block_join_plan(litryn_allocator allocator,
                                              const litryn_authored_text_edit_request *r,
                                              litryn_authored_content_scope scope,
                                              litryn_authored_edit_line_ending ending, bool forward,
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
    *out_applies = false;
    const size_t at = r->selection.start;
    if (r->selection.length || r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START ||
        r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        return LITRYN_OK;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_origin a;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &a);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || a.source_entry || at < a.start || at > a.start + a.length)
    {
        return status;
    }
    break_walk_path w;
    status = break_walk(r, scope, a.start, false, false, &w, &work);
    /* A block standing alone in the story's Content (level 0), or written in its Paragraph. */
    const bool alone = w.found && w.depth && w.path[0].core == LITRYN_AUTHORED_CORE_BLOCK;
    if (status != LITRYN_OK || !w.found || !w.depth ||
        (w.path[0].kind != LITRYN_AUTHORED_PARAGRAPH && !alone) || w.container != SIZE_MAX ||
        w.list != SIZE_MAX)
    {
        return status;
    }
    /* Inside that block, or outside any. */
    size_t inner = alone ? 0 : SIZE_MAX;
    for (size_t i = 1; i < w.depth; ++i)
    {
        if (w.path[i].core == LITRYN_AUTHORED_CORE_BLOCK)
        {
            if (i != 1 || inner != SIZE_MAX)
            {
                return LITRYN_OK;
            }
            inner = i;
        }
    }
    const block_place top =
        alone ? (block_place){scope.content, w.index[0], w.index[0]}
              : (block_place){w.handles[0], w.index[1 < w.depth ? 1 : 0], w.index[0]};
    break_step block = {0};
    litryn_authored_handle call = litryn_authored_handle_null(),
                           text = litryn_authored_handle_null();
    block_place text_at = {0}, block_at = top;
    bool ok = false;
    /* `before`: the block stands before the text (the text joins its last paragraph). */
    bool before = false;
    if (inner != SIZE_MAX)
    {
        /* The caret at the block's first text (Backspace) or last (Delete). */
        block = w.path[inner];
        call = w.handles[inner];
        status =
            join_edge(r, scope, &w, inner + 1, forward ? block.interior_end : block.interior_start,
                      at, !forward, &ok, &work);
        if (status != LITRYN_OK || !ok)
        {
            return status;
        }
        status = block_beside(r, scope, top, forward, &text, &text_at, &work);
        before = forward;
        if (status == LITRYN_OK && !litryn_authored_handle_is_valid(text))
        {
            /* The block's text starts or ends its story: the key changes nothing, as in Word. */
            *out_applies = true;
            *out_plan = NULL;
            *out_disposition = LITRYN_AUTHORED_EDIT_NOOP;
            *out_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            if (out_measurement)
            {
                *out_measurement = work;
            }
            return LITRYN_OK;
        }
    }
    else
    {
        /* The caret at the paragraph's text's start (Backspace) or end (Delete): its run's edge. */
        litryn_authored_handle child = litryn_authored_handle_null();
        size_t index = 0;
        if (w.depth > 1)
        {
            child = w.handles[1];
            index = w.index[1];
        }
        else
        {
            status = flow_child(r->result, w.handles[0], a.start, &child, &index, &work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
        {
            return status;
        }
        litryn_authored_origin held;
        status = litryn_edit_node_whole(r->result, child, &held);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        status = join_edge(r, scope, &w, 1, forward ? held.start + held.length : held.start, at,
                           !forward, &ok, &work);
        if (status != LITRYN_OK || !ok)
        {
            return status;
        }
        if (!forward)
        {
            /* The Text's start at the text's start: past whitespace Text before it only. */
            bool blank = false;
            status = flow_blank(r, a.start, at, &blank, &work);
            if (status != LITRYN_OK || !blank)
            {
                return status;
            }
        }
        else
        {
            bool blank = false;
            status = flow_blank(r, at, a.start + a.length, &blank, &work);
            if (status != LITRYN_OK || !blank)
            {
                return status;
            }
        }
        const block_place here = {w.handles[0], index, w.index[0]};
        status = block_beside(r, scope, here, forward, &call, &block_at, &work);
        if (status == LITRYN_OK && litryn_authored_handle_is_valid(call))
        {
            status = block_call(r, scope, call, &block, &ok, &work);
        }
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(call) || !ok)
        {
            return status;
        }
        text = child;
        text_at = here;
        before = !forward;
    }
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(text))
    {
        return status;
    }
    if (inner != SIZE_MAX)
    {
        /* An empty paragraph beside the block: it goes, with the whitespace between it and what
         * follows, or between the block and it where the story ends there. */
        litryn_authored_origin held = {0};
        status = litryn_edit_node_whole(r->result, text, &held);
        size_t marker_end = 0;
        if (status == LITRYN_OK && !held.source_entry)
        {
            status = flow_marker(r, text_at.paragraph, held.start, &marker_end, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (marker_end)
        {
            litryn_authored_plan_edit edit = {held.start, block.whole.start - held.start, NULL, 0};
            if (forward)
            {
                size_t to = marker_end;
                for (; status == LITRYN_OK && to < r->expected_length; ++to)
                {
                    unsigned char byte;
                    status = flow_byte(r, to, &byte, &work);
                    if (status != LITRYN_OK || !flow_space(byte))
                    {
                        break;
                    }
                }
                unsigned char byte = '}';
                if (status == LITRYN_OK && to < r->expected_length)
                {
                    status = flow_byte(r, to, &byte, &work);
                }
                const size_t block_end = block.whole.start + block.whole.length;
                edit = byte == '}'
                           ? (litryn_authored_plan_edit){block_end, marker_end - block_end, NULL, 0}
                           : (litryn_authored_plan_edit){held.start, to - held.start, NULL, 0};
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            *out_applies = true;
            const litryn_authored_edit_affinity side =
                forward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            return litryn_authored_plan_batch(
                allocator,
                (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                             r->expected_length},
                &edit, 1, edit.start, edit.start + edit.delete_length,
                forward ? at : at - edit.delete_length, 0, side, side,
                LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
                out_disposition, out_capability, out_measurement);
        }
    }
    /* The text beside is an ordinary paragraph's inline content. */
    status = block_inline(r, text, &ok, &work);
    if (status != LITRYN_OK || !ok)
    {
        return status;
    }
    size_t p_start = 0, p_end = 0, other = SIZE_MAX;
    bool marker = false;
    status = block_edge_paragraph(r, &block, call, before, &p_start, &p_end, &marker, &other, &ok,
                                  &work);
    if (status != LITRYN_OK || !ok)
    {
        return status;
    }
    const size_t block_end = block.whole.start + block.whole.length;
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0, post = 0;
    unsigned char kept = 0, closer[BREAK_HEADER], header[BREAK_HEADER], lines[4];
    litryn_authored_edit_affinity affinity =
        forward ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    if (marker)
    {
        /* The empty paragraph at the block's edge goes, with the separator inside the block: only
         * where the key reaches it from the text beside (the marker's own keys are its planner's).
         */
        if (inner != SIZE_MAX || other == SIZE_MAX)
        {
            return LITRYN_OK;
        }
        edits[edit_count++] = before
                                  ? (litryn_authored_plan_edit){other, p_end - other, NULL, 0}
                                  : (litryn_authored_plan_edit){p_start, other - p_start, NULL, 0};
        post = before ? at - (p_end - other) : at;
        goto planned;
    }
    if (before)
    {
        /* The text after the block joins its last paragraph: the seam goes, the closing moves to
         * the end of the text's run. */
        size_t t_start = block_end;
        for (; t_start < r->expected_length; ++t_start)
        {
            unsigned char byte;
            status = flow_byte(r, t_start, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        size_t run_end = 0;
        if (status == LITRYN_OK)
        {
            status = block_run_end(r, text_at.paragraph, text_at.index, &run_end, &work);
        }
        const size_t closing = block_end - block.interior_end;
        if (status == LITRYN_OK)
        {
            status = block_seam_space(r, p_end, t_start, &kept, &work);
        }
        if (status != LITRYN_OK || closing > BREAK_HEADER || run_end < t_start)
        {
            return status;
        }
        status = litryn_source_copy(r->source, r->expected_revision, block.interior_end, closing,
                                    closer);
        work.source_bytes_copied += closing;
        if (status != LITRYN_OK)
        {
            return status;
        }
        edits[edit_count++] =
            (litryn_authored_plan_edit){p_end, t_start - p_end, &kept, kept ? 1u : 0u};
        edits[edit_count++] = (litryn_authored_plan_edit){run_end, 0, closer, closing};
        post = p_end + (kept ? 1u : 0u);
        goto planned;
    }
    {
        /* The block's first paragraph joins the text before it: the seam and the block's header go;
         * the header opens the block again before the paragraphs it keeps, or its closing goes. */
        size_t t_end = block.whole.start;
        for (; t_end > 0; --t_end)
        {
            unsigned char byte;
            status = flow_byte(r, t_end - 1, &byte, &work);
            if (status != LITRYN_OK || !flow_space(byte))
            {
                break;
            }
        }
        const size_t opening = block.interior_start - block.whole.start;
        unsigned char first = 0;
        if (status == LITRYN_OK)
        {
            status = block_seam_space(r, t_end, block.whole.start, &first, &work);
        }
        if (status == LITRYN_OK && !first)
        {
            status = block_seam_space(r, block.interior_start, p_start, &first, &work);
        }
        if (status != LITRYN_OK || opening > BREAK_HEADER)
        {
            return status;
        }
        kept = first;
        edits[edit_count++] =
            (litryn_authored_plan_edit){t_end, p_start - t_end, &kept, kept ? 1u : 0u};
        post = t_end + (kept ? 1u : 0u);
        if (other != SIZE_MAX)
        {
            status = litryn_source_copy(r->source, r->expected_revision, block.whole.start, opening,
                                        header);
            work.source_bytes_copied += opening;
            edits[edit_count++] = (litryn_authored_plan_edit){other, 0, header, opening};
        }
        else
        {
            /* What follows the block in its source paragraph stays a paragraph of its own. */
            size_t next = block_end;
            for (; status == LITRYN_OK && next < r->expected_length; ++next)
            {
                unsigned char byte;
                status = flow_byte(r, next, &byte, &work);
                if (status != LITRYN_OK || !flow_space(byte))
                {
                    break;
                }
            }
            /* The block's own Paragraph, whether the caret is in the block or in the text
             * before. */
            litryn_authored_origin holder = block.whole;
            if (status == LITRYN_OK &&
                !litryn_authored_handle_equal(block_at.paragraph, scope.content))
            {
                status = litryn_edit_node_whole(r->result, block_at.paragraph, &holder);
                ++work.authored_records_inspected;
            }
            size_t count = 0;
            if (status == LITRYN_OK)
            {
                status = block_lines(r, p_end, next, &count, &work);
            }
            if (status != LITRYN_OK)
            {
                return status;
            }
            size_t need = 0;
            if (next < holder.start + holder.length && count < 2)
            {
                need = 2 - count;
            }
            const unsigned char *separator;
            size_t width;
            litryn_edit_single_line_ending_bytes(ending, &separator, &width);
            for (size_t i = 0; i < need; ++i)
            {
                memcpy(lines + i * width, separator, width);
            }
            edits[edit_count++] = (litryn_authored_plan_edit){
                block.interior_end, block_end - block.interior_end, lines, need * width};
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
planned:
    *out_applies = true;
    {
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        status = litryn_edit_join_inline_check(r->source, r->syntax, edits, edit_count, &work,
                                               &capability);
        if (status == LITRYN_OK && (work.authored_records_inspected > scope.records ||
                                    work.text_fragments_inspected > scope.records ||
                                    work.context_bytes_inspected > scope.bytes))
        {
            status = LITRYN_ERROR_LIMIT;
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status != LITRYN_OK
                       ? status
                       : litryn_edit_unsupported(capability, work, out_plan, out_disposition,
                                                 out_capability, out_measurement);
        }
    }
    if (edit_count == 2 && edits[1].start < edits[0].start)
    {
        const litryn_authored_plan_edit swap = edits[0];
        edits[0] = edits[1];
        edits[1] = swap;
    }
    return litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, edit_count, edits[0].start,
        edits[edit_count - 1].start + edits[edit_count - 1].delete_length, post, 0, affinity,
        affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
}

/* Replacing a paragraph reference owns only its symbol, not its Content. The
 * caller supplies an exact current Style discovery handle; its enclosing source
 * authority is proved independently here before any inner-body projection. */
/* A paragraph's own scope for a paragraph style (`composition` false: a \\block or a style
 * scope whose subject the planner replaces, or a list item or caption whose `style:` option it
 * writes) or for its composition (true: also a heading's call; each holds its composition among
 * its own options as a \\block does, LANGUAGE §6 step 1, whatever other options it has). */
static litryn_result paragraph_scope_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope outer,
    litryn_authored_handle style, bool composition, litryn_authored_format_range **out_range,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!litryn_authored_handle_is_valid(style))
    {
        return litryn_authored_content_format_range_create(allocator, request, last_text, outer,
                                                           out_range, out_capability, out_work);
    }
    if (!litryn_allocator_is_valid(allocator) || !request || !out_range || !out_capability ||
        !out_work || !outer.records || !outer.bytes || !request->selection.length ||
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
    bool composition_scope = false;
    bool options = false; /* An option-less \\block is a plain paragraph scope. */
    bool composition_only = false;
    bool style_option = false; /* A list item's, a caption's or a cell's `style:` option. */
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
    litryn_authored_origin whole;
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
                   construct.core_form == LITRYN_AUTHORED_CORE_CELL;
    /* A row: the paragraph is a bare cell's, the row's text between `|`s (LANGUAGE §8), whose
     * own scope is new, the \\cell the caller writes round it; the row's options are not its. */
    row = construct.core_form == LITRYN_AUTHORED_CORE_ROW;
    if (!construct.complete ||
        (construct.core_form != LITRYN_AUTHORED_CORE_STYLE &&
         construct.core_form != LITRYN_AUTHORED_CORE_BLOCK && !(composition && element) &&
         !style_option && !row) ||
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
        options = true;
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
            /* A block's composition properties are its own flat options. */
            composition_scope =
                composition_scope ||
                litryn_property_class_of(spelling, origin.length) == LITRYN_PROPERTY_COMPOSITION;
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
    composition_only = element || (!row && !style_option && !value.length && !composition_scope &&
                                   (options || construct.core_form != LITRYN_AUTHORED_CORE_BLOCK));
    if ((!composition && composition_only) || !litryn_authored_handle_is_valid(body) ||
        value.source_entry || (value.length && value.start < whole.start) ||
        value.start > whole.start + whole.length ||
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
    const size_t bytes = sizeof(*range) + sizeof(format_paragraph);
    status = litryn_edit_allocate_counted(allocator, bytes, alignof(litryn_authored_format_range),
                                          (void **)&range, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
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
    *p = (format_paragraph){.owner = style,
                            .start = request->selection.start,
                            .end = request->selection.start + request->selection.length};
    litryn_authored_profile_context root;
    /* A windowed caller's window and realized objects hold in the scope's body too. A list
     * item's or a table cell's body is block text, its paragraph a Paragraph of its own: the one
     * paragraph it holds is projected as a window at the selection reads it (a second refuses). */
    bool held = false;
    if (construct.core_form == LITRYN_AUTHORED_CORE_ITEM ||
        construct.core_form == LITRYN_AUTHORED_CORE_CELL)
    {
        for (size_t i = 0; i < node.child_count; ++i)
        {
            litryn_authored_handle child;
            litryn_authored_node_info child_node;
            status = litryn_authored_result_child(request->result, body, i, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(request->result, child, &child_node);
            }
            work.authored_records_inspected += 2;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (child_node.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR ||
                (child_node.kind == LITRYN_AUTHORED_PARAGRAPH && held))
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
                goto done;
            }
            held = held || child_node.kind == LITRYN_AUTHORED_PARAGRAPH;
        }
    }
    const litryn_authored_content_scope inner = {
        .content = body,
        .records = outer.records,
        .bytes = outer.bytes,
        .windowed = outer.windowed || held,
        .window_start = outer.windowed ? outer.window_start : request->selection.start,
        .window_end = outer.windowed ? outer.window_end : request->selection.start,
        .realized = outer.realized};
    status = litryn_edit_project_edit_content(
        &inner, allocator, request->source, request->syntax, request->result, request->source_id,
        request->expected_revision, request->expected_length, body, litryn_authored_handle_null(),
        &p->current.projection, &p->current.block, &root, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    p->current.paragraph = root.whole_origin;
    /* Even a suppressed/empty second paragraph is a sibling, not permission
     * to restyle the whole Content on behalf of its one visible paragraph. */
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(p->current.projection);
         ++i)
    {
        litryn_authored_profile_event event;
        status = litryn_authored_profile_projection_event(p->current.projection, i, &event);
        ++work.profile_events_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (event.kind == LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
            goto done;
        }
    }
    for (size_t side = 0; side < 2; ++side)
    {
        status = litryn_edit_formatted_projection_text(
            &p->current, side ? last_text : request->target, &capability, &work);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        const size_t position = side ? p->end : p->start;
        if (position < p->current.leaf_start || position > p->current.leaf_end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }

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
            range->paragraph_scope = !row;
            range->scope_owner = style;
            range->paragraph_style = value;
            range->composition_only = composition_only;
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

litryn_result litryn_authored_paragraph_style_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope outer,
    litryn_authored_handle style, litryn_authored_format_range **out_range,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    return paragraph_scope_range_create(allocator, request, last_text, outer, style, false,
                                        out_range, out_capability, out_work);
}

litryn_result litryn_authored_paragraph_composition_range_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_handle last_text, litryn_authored_content_scope outer,
    litryn_authored_handle scope, litryn_authored_format_range **out_range,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    return paragraph_scope_range_create(allocator, request, last_text, outer, scope, true,
                                        out_range, out_capability, out_work);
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

/* Iterative max-heap ordering: O(E log E) worst case, constant auxiliary
 * storage, and no allocator or libc sorting dependency. Equal starts remain
 * separate records for the normalization/conflict checks below. */
static void format_edit_sift(litryn_authored_plan_edit *edits, size_t root, size_t count)
{
    while (root < count / 2)
    {
        /* The parent bound proves both multiplication and child + 1 safe. */
        size_t child = root * 2 + 1;
        if (child + 1 < count && edits[child].start < edits[child + 1].start)
        {
            ++child;
        }
        if (edits[root].start >= edits[child].start)
        {
            break;
        }
        const litryn_authored_plan_edit saved = edits[root];
        edits[root] = edits[child];
        edits[child] = saved;
        root = child;
    }
}

static void format_edits_order(litryn_authored_plan_edit *edits, size_t count)
{
    for (size_t parent = count / 2; parent != 0; --parent)
    {
        format_edit_sift(edits, parent - 1, count);
    }
    while (count > 1)
    {
        --count;
        const litryn_authored_plan_edit saved = edits[0];
        edits[0] = edits[count];
        edits[count] = saved;
        format_edit_sift(edits, 0, count);
    }
}

/* Where a selection endpoint lands after the edits: an edit at the endpoint counts before it when
 * `start` (its insertion joins the selection's start, or a shield joins its end). Such an edit's
 * deleted bytes lie after the endpoint: removing a wrapper's closer after a selected `\space`
 * and writing its `{}` there leaves the endpoint after the `{}`. */
static litryn_result format_map_endpoint(const litryn_authored_plan_edit *edits, size_t count,
                                         size_t position, bool start, size_t *out)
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
static litryn_result format_fragment_valid(const litryn_authored_paragraph_text_request *request,
                                           litryn_authored_text_fragment fragment, size_t start,
                                           size_t end, bool *out_valid,
                                           litryn_authored_edit_measurement *work)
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

/* The selected break's empty right side resolves to the current body slot.
 * Both single-Paragraph and document routes use this same source-trivia proof. */
static litryn_result range_break_vacancy(const litryn_authored_paragraph_text_request *r,
                                         const format_paragraph *p,
                                         litryn_authored_edit_line_ending ending,
                                         size_t *original_post,
                                         litryn_authored_edit_measurement *work,
                                         litryn_authored_edit_capability *capability)
{
    litryn_result status;
    /* Select the canonical current vacancy after this Paragraph; raw
     * separator bytes and the next owner are not additional caret stops. */
    litryn_authored_handle body;
    litryn_authored_origin origin;
    litryn_authored_node_info info;
    status = litryn_edit_root_content(r->result, &body, &origin);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(r->result, body, &info);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.child_count == SIZE_MAX)
    {
        status = LITRYN_ERROR_OVERFLOW;
        return status;
    }
    litryn_authored_paragraph_gap slot = {.body = body, .slot_count = info.child_count + 1};
    const litryn_authored_text_edit_request positioned = {.source = r->source,
                                                          .syntax = r->syntax,
                                                          .result = r->result,
                                                          .source_id = r->source_id,
                                                          .expected_revision = r->expected_revision,
                                                          .expected_length = r->expected_length,
                                                          .line_ending = ending};
    status = litryn_edit_position_slot(&positioned, &slot, p->current.paragraph.start, work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (slot.slot + 1 == info.child_count)
    {
        size_t body_start;
        size_t body_end;
        status =
            litryn_edit_deletion_body(r, &body, &origin, &body_start, &body_end, capability, work);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        bool white, newline;
        status = litryn_edit_whitespace_source_range(r->source, r->expected_revision,
                                                     p->current.paragraph.start +
                                                         p->current.paragraph.length,
                                                     body_end, false, &white, &newline, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!white)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            return status;
        }
        *original_post = body_end;
    }
    else
    {
        litryn_authored_handle next;
        litryn_authored_origin next_origin;
        bool marker;
        status = litryn_edit_position_child(&positioned, body, slot.slot + 1, &next, &next_origin,
                                            &marker, capability, work);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        bool white, newline;
        status = litryn_edit_whitespace_source_range(
            r->source, r->expected_revision,
            p->current.paragraph.start + p->current.paragraph.length, next_origin.start, false,
            &white, &newline, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!white)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            return status;
        }
        *original_post = next_origin.start;
    }
    return LITRYN_OK;
}

static litryn_result range_break_prefix(const litryn_authored_paragraph_text_request *r, size_t end,
                                        litryn_authored_edit_measurement *work,
                                        litryn_authored_edit_capability *capability)
{
    unsigned char byte;
    litryn_result status =
        litryn_edit_source_byte(r->source, r->expected_revision, end, &byte, work);
    /* `--` opens a comment and `[` or `{` could attach or open a group; former marker bytes such
     * as `1.`, `=` or `>` are ordinary prose. */
    if (status == LITRYN_OK && strchr("-[{", byte) != NULL)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY;
    }
    return status;
}

/* The range owns one current projection. Replacement borrows it, validates both
 * source endpoints and every relied-on fragment, and retains no frontend storage. */
typedef enum range_text_intention
{
    RANGE_TEXT_REPLACE,
    RANGE_TEXT_DELETE,
    RANGE_TEXT_PARAGRAPH_BREAK
} range_text_intention;

static litryn_result
range_text_plan(litryn_allocator allocator, const litryn_authored_format_range *range,
                const void *replacement, size_t replacement_length, range_text_intention intention,
                litryn_authored_edit_line_ending ending, litryn_authored_text_edit_plan **out_plan,
                litryn_authored_edit_disposition *out_disposition,
                litryn_authored_edit_capability *out_capability,
                litryn_authored_edit_measurement *out_measurement)
{
    const bool deletion = intention == RANGE_TEXT_DELETE;
    const bool breaking = intention == RANGE_TEXT_PARAGRAPH_BREAK;
    const bool replacing = intention == RANGE_TEXT_REPLACE;

    if (!litryn_allocator_is_valid(allocator) || range == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        (replacement_length != 0 && replacement == NULL))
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
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    bool horizontal;
    if (range->count != 1 ||
        !litryn_authored_handle_equal(r->paragraph, range->request.last_paragraph) ||
        range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT ||
        (replacing && replacement_length == 0) ||
        (replacing && !litryn_edit_replacement_valid(replacement, replacement_length, &horizontal)))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const format_paragraph *p = &range->paragraphs[0];
    const litryn_authored_profile_projection *projection = p->current.projection;
    const size_t nc = litryn_authored_profile_projection_context_count(projection);
    const size_t ne = litryn_authored_profile_projection_event_count(projection);
    litryn_edit_format_scope local_scopes[24];
    litryn_edit_format_scope *scopes = local_scopes;
    unsigned char local_payload[256];
    unsigned char *payload = local_payload;
    size_t scope_bytes = 0;
    size_t payload_bytes = 0;
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    size_t start = 0;
    size_t end = 0;
    bool endpoints[2] = {false, false}, left_space = true, right_space = true;
    bool previous_space = true, following = false;
    size_t prefix_start = 0;
    size_t prefix_end = 0;
    size_t suffix_start = 0;
    size_t suffix_end = 0;
    bool prefix = false, suffix = false, prefix_ordinary = false, suffix_ordinary = false;
    bool past = false; /* A separator after the range was read. */
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    if (nc > SIZE_MAX / (3 * sizeof(*scopes)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (nc > 8)
    {
        scope_bytes = nc * 3 * sizeof(*scopes);
        status = litryn_edit_allocate_counted(
            allocator, scope_bytes, alignof(litryn_edit_format_scope), (void **)&scopes, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    /* A span the range crosses or holds is closed and reopened with its own header (LANGUAGE
     * §12: a blank line inside an inline body is an error). */
    status = litryn_edit_format_projection_scopes(r, projection, true, scopes, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    size_t headers = 0; /* The spans' header bytes, beyond the 9 a fixed scope's two edges take. */
    for (size_t i = 0; i < nc; ++i)
    {
        if (scopes[i].source_header &&
            !litryn_edit_add_size(headers, scopes[i].spelling.opening_length, &headers))
        {
            status = LITRYN_ERROR_OVERFLOW;
            goto done;
        }
    }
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
        if ((breaking || deletion) && event.kind == LITRYN_AUTHORED_PROFILE_PARAGRAPH_SEPARATOR)
        {
            /* A flow paragraph's separator (a \\block's body): text past it is another
             * paragraph's, kept as it is, never this one's prefix or suffix. */
            litryn_authored_origin parted;
            status = litryn_edit_node_whole(r->result, event.owner, &parted);
            ++work.authored_records_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (!parted.source_entry && parted.start + parted.length <= p->start)
            {
                prefix = prefix_ordinary = false;
            }
            else if (!parted.source_entry && parted.start >= p->end)
            {
                past = true;
            }
            continue;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT || past)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
        ++work.text_fragments_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        bool valid;
        status = format_fragment_valid(r, fragment, p->start, p->end, &valid, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!valid || fragment.kind == LITRYN_AUTHORED_TEXT_INVALID)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        const size_t a = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
        const size_t b = fragment.origin.start + fragment.origin.length - event.suppressed_suffix +
                         (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
        for (size_t side = 0; side < 2; ++side)
        {
            const size_t position = side ? p->end : p->start;
            const litryn_authored_handle owner = side ? range->request.last_text : r->text;
            const litryn_authored_edit_affinity affinity =
                side ? r->selection.end_affinity : r->selection.start_affinity;
            const bool interior =
                fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                position > fragment.origin.start + event.suppressed_prefix &&
                position < fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
            if (litryn_authored_handle_equal(owner, event.owner) && a < b && a <= position &&
                position <= b && (interior || position == a || position == b) &&
                (position != a || affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT) &&
                (position != b || affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
            {
                endpoints[side] = true;
            }
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        scopes[event.context].content = true;
        if (b > p->end)
        {
            scopes[event.context].selected = true; /* Retained visible suffix. */
        }
        /* The immediate retained source units are derived from projection origins,
         * never a backward spelling search. Literal ordinary separators are one
         * byte; folded/atomic contributions retain their complete source extent. */
        if ((deletion || breaking) && a < p->start)
        {
            prefix = true;
            prefix_end = b < p->start ? b : p->start;
            prefix_start = a;
            prefix_ordinary = fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                              fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char byte;
                status = litryn_edit_source_byte(r->source, r->expected_revision, prefix_end - 1,
                                                 &byte, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                prefix_ordinary = byte == ' ' || byte == '\t';
                prefix_start = prefix_end - 1;
            }
        }
        if ((deletion || breaking) && !suffix && b > p->end)
        {
            suffix = true;
            suffix_start = a > p->end ? a : p->end;
            suffix_end = b;
            suffix_ordinary = fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                              fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char byte;
                status = litryn_edit_source_byte(r->source, r->expected_revision, suffix_start,
                                                 &byte, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                suffix_ordinary = byte == ' ' || byte == '\t';
                suffix_end = suffix_start + 1;
            }
        }
        const bool atom_space = fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                                fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE ||
                                fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                                fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK;
        if (b <= p->start)
        {
            previous_space = atom_space;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char byte;
                status =
                    litryn_edit_source_byte(r->source, r->expected_revision, b - 1, &byte, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                previous_space = byte == ' ' || byte == '\t';
            }
            continue;
        }
        if (a >= p->end)
        {
            if (!following)
            {
                right_space = atom_space;
                if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
                {
                    unsigned char byte;
                    status =
                        litryn_edit_source_byte(r->source, r->expected_revision, a, &byte, &work);
                    if (status != LITRYN_OK)
                    {
                        goto done;
                    }
                    right_space = byte == ' ' || byte == '\t';
                }
                following = true;
            }
            continue;
        }
        /* New cross-scope joins do not consume a forced-line suppression domain.
         * Existing same-Text replacement retains its independent line analysis. */
        if (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        if (first == SIZE_MAX)
        {
            first = event.context;
            start = p->start > a ? p->start : a;
            left_space = previous_space;
            if (start > a)
            {
                unsigned char byte;
                status = litryn_edit_source_byte(r->source, r->expected_revision, start - 1, &byte,
                                                 &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                left_space = byte == ' ' || byte == '\t';
            }
        }
        last = event.context;
        end = p->end < b ? p->end : b;
        if (end < b)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(r->source, r->expected_revision, end, &byte, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
            right_space = byte == ' ' || byte == '\t';
            following = true;
        }
    }
    if (!endpoints[0] || !endpoints[1] || first == SIZE_MAX || start >= end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    /* Propagate suffix coverage once, without reacquiring any leaf context. */
    for (size_t i = nc; i-- > 1;)
    {
        litryn_authored_profile_context context;
        status = litryn_authored_profile_projection_context(projection, i, &context);
        ++work.profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (context.parent >= i)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
            goto done;
        }
        scopes[context.parent].selected |= scopes[i].selected;
        scopes[context.parent].content |= scopes[i].content;
        if (!scopes[i].content && scopes[i].start >= start && scopes[i].end <= end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    litryn_edit_format_scope *left = scopes + nc;
    litryn_edit_format_scope *right = scopes + 2 * nc;
    size_t nl;
    size_t nr;
    status = litryn_edit_format_projection_path(projection, scopes, first, left, &nl);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_format_projection_path(projection, scopes, last, right, &nr);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (breaking)
    {
        /* A \\block or \\format around the selection is its container (no spelling): the
         * separator goes inside its body, so it is neither closed nor reopened. Inside a fixed
         * scope that Enter closes, it would be closed by that scope's brace: refuse; and inside a
         * heading, an item, a caption or a cell, which holds one paragraph, or a \\link, which
         * one break would make two links. */
        for (size_t side = 0; side < 2; ++side)
        {
            litryn_edit_format_scope *path = side ? right : left;
            size_t *n = side ? &nr : &nl;
            for (size_t i = 0; i < *n; ++i)
            {
                if (path[i].container)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                    goto done;
                }
            }
            while (*n != 0 && !path[*n - 1].spelling.opening_length)
            {
                if (path[*n - 1].container)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                    goto done;
                }
                --*n;
            }
            for (size_t i = 0; i < *n; ++i)
            {
                if (!path[i].spelling.opening_length)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                    goto done;
                }
            }
        }
    }
    if (deletion || breaking)
    {
        /* Trim only completely consumed envelope edges. Unlike replacement,
         * deletion contributes no character to retain the selected-start path. */
        size_t consumed = 0;
        while (consumed < nl && start == left[consumed].open_end)
        {
            start = left[consumed++].start;
        }
        memmove(left, left + consumed, (nl - consumed) * sizeof(*left));
        nl -= consumed;
        consumed = 0;
        while (consumed < nr && end == right[consumed].close)
        {
            end = right[consumed++].end;
        }
        memmove(right, right + consumed, (nr - consumed) * sizeof(*right));
        nr -= consumed;
        if (deletion && !prefix && !suffix)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done; /* Complete loss uses the independent structural clearer. */
        }
        if (deletion && (prefix || suffix) && start)
        {
            /* All of a transparent scope's text (a \\block's or a \\format's body) while its
             * paragraph goes on: its braces would stay empty and the line end beside them be
             * re-spelled. A scope left with no text is the structural clearer's, as above. */
            unsigned char open = 0;
            unsigned char close = 0;
            status =
                litryn_edit_source_byte(r->source, r->expected_revision, start - 1, &open, &work);
            if (status == LITRYN_OK)
            {
                status =
                    litryn_edit_source_byte(r->source, r->expected_revision, end, &close, &work);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (open == '{' && close == '}')
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK;
                goto done;
            }
        }
    }
    /* Shared ancestors survive in place. The payload stays on the first selected
     * content's path; then close it and reopen only the retained suffix path. */
    while (!breaking && nl != 0 && nr != 0 && left[nl - 1].start == right[nr - 1].start)
    {
        --nl;
        --nr;
    }
    size_t empty = 0;
    while (empty < nr && end == right[empty].close)
    {
        end = right[empty].end;
        ++empty;
    }
    for (size_t i = empty; i < nr; ++i)
    {
        if (!right[i].selected)
        {
            /* Hidden trailing source does not justify an empty reopened scope. */
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    if (replacing &&
        ((((const unsigned char *)replacement)[0] == '\n' && prefix_ordinary) ||
         (((const unsigned char *)replacement)[replacement_length - 1] == '\n' && suffix)))
    {
        /* This cross-scope path cannot yet re-spell an outside separator or
         * certify a trailing-break caret in a retained different Text owner. */
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    /* Hyphens are written as typed; the batch check refuses a comment opener the edges leave. */
    size_t encoded = 1;
    size_t capacity;
    bool pipe = false;
    status = replacing ? litryn_edit_pipe(r->syntax, r->selection.start, replacement,
                                          replacement_length, &pipe, &work)
                       : LITRYN_OK;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if ((replacing && !litryn_edit_encode_literal(NULL, &encoded, replacement, replacement_length,
                                                  left_space, right_space, pipe)) ||
        nc > SIZE_MAX / 9 || !litryn_edit_add_size(encoded, nc * 9, &capacity) ||
        !litryn_edit_add_size(capacity, headers, &capacity) ||
        (breaking && !litryn_edit_add_size(capacity, range->persistent_right ? 28 : 16, &capacity)))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    if (capacity > sizeof(local_payload))
    {
        payload_bytes = capacity;
        status =
            litryn_edit_allocate_counted(allocator, payload_bytes, 1, (void **)&payload, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    size_t used = 0;
    if (replacing)
    {
        (void)litryn_edit_encode_literal(payload, &used, replacement, replacement_length,
                                         left_space, right_space, pipe);
    }
    size_t post;
    if (!litryn_edit_add_size(start, used, &post))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    for (size_t i = 0; i < nl; ++i)
    {
        payload[used++] = '}';
    }
    if (breaking)
    {
        if ((!prefix && nl != 0) || (!suffix && nr != empty))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
        if (!prefix)
        {
            memcpy(payload + used, "\\blankline{}", 12);
            used += 12;
        }
        const unsigned char *separator;
        size_t separator_length;
        litryn_edit_line_ending_bytes(ending, &separator, &separator_length);
        memcpy(payload + used, separator, separator_length);
        used += separator_length;
    }
    for (size_t i = nr; i-- > empty;)
    {
        if (right[i].source_header)
        {
            status = litryn_source_copy(r->source, r->expected_revision, right[i].start,
                                        right[i].spelling.opening_length, payload + used);
            work.source_bytes_copied += right[i].spelling.opening_length;
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        else
        {
            memcpy(payload + used, right[i].spelling.opening, right[i].spelling.opening_length);
        }
        used += right[i].spelling.opening_length;
    }
    size_t marker_offset = SIZE_MAX;
    if (breaking && range->persistent_right && !suffix)
    {
        marker_offset = used;
        memcpy(payload + used, "\\blankline{}", 12);
        used += 12;
    }
    if (breaking)
    {
        static const unsigned char space[] = "\\space{}";
        litryn_authored_plan_edit edits[3];
        size_t count = 0;
        if (prefix_ordinary)
        {
            edits[count++] =
                (litryn_authored_plan_edit){prefix_start, prefix_end - prefix_start, space, 8};
        }
        edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
        if (suffix_ordinary)
        {
            edits[count++] =
                (litryn_authored_plan_edit){suffix_start, suffix_end - suffix_start, space, 8};
        }
        /* A new Paragraph start must not expose block syntax. Complete escaped
         * atoms and canonical reopened scopes already shield their own spelling.
         * Refuse other unproved punctuation/digit prefixes before publication. */
        if (suffix && nr == empty && !suffix_ordinary)
        {
            status = range_break_prefix(r, end, &work, &capability);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        for (size_t i = 0; i < count; ++i)
        {
            if (i && edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
            status = litryn_edit_validate_generated_command_boundary(
                r->source, r->syntax, p->syntax_entry, edits[i].start + edits[i].delete_length,
                edits[i].insert, edits[i].insert_length, &work, &capability);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        status =
            litryn_edit_command_batch_check(r->source, r->syntax, edits, count, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        size_t original_post = suffix_start;
        if (!suffix && !range->persistent_right)
        {
            status = range_break_vacancy(r, p, ending, &original_post, &work, &capability);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        status = format_map_endpoint(
            edits, count, marker_offset == SIZE_MAX ? original_post : start, false, &post);
        if (status == LITRYN_OK && marker_offset != SIZE_MAX &&
            !litryn_edit_add_size(post, marker_offset, &post))
        {
            status = LITRYN_ERROR_OVERFLOW;
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length,
            post, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, &plan,
            &disposition, &capability, &work);
        if (status == LITRYN_OK && plan && !suffix)
        {
            litryn_authored_plan_draft_get(plan)->post_selection.kind =
                range->persistent_right ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                        : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        }
        goto done;
    }
    if (deletion)
    {
        static const unsigned char space[] = "\\space{}";
        litryn_authored_plan_edit edits[3];
        size_t count = 0;
        const bool shield_left = prefix_ordinary && !suffix;
        const bool shield_right = suffix_ordinary && (!prefix || prefix_ordinary);
        if (shield_left)
        {
            edits[count++] = (litryn_authored_plan_edit){prefix_start, prefix_end - prefix_start,
                                                         space, sizeof(space) - 1};
        }
        edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
        if (shield_right)
        {
            edits[count++] = (litryn_authored_plan_edit){suffix_start, suffix_end - suffix_start,
                                                         space, sizeof(space) - 1};
        }
        /* Prospective joins include the neighboring shield, if any. Never let
         * deletion expose a command Content attachment or structural punctuation. */
        unsigned char before = 0;
        unsigned char after = 0;
        if (start > p->current.paragraph.start)
        {
            status =
                litryn_edit_source_byte(r->source, r->expected_revision, start - 1, &before, &work);
        }
        if (status == LITRYN_OK && end < p->current.paragraph.start + p->current.paragraph.length)
        {
            status = litryn_edit_source_byte(r->source, r->expected_revision, end, &after, &work);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (shield_left && prefix_end == start)
        {
            before = ')';
        }
        if (shield_right && suffix_start == end)
        {
            after = '\\';
        }
        /* A line end after the deletion stays one: the paragraph's own when nothing follows, a
         * soft break before an ordinary suffix otherwise (a space either side is shielded above);
         * one beside a forced break is retained formatting and refuses. */
        if ((used == 0 && (litryn_edit_format_joined_punctuation(before, after) || after == '-' ||
                           before == '\n' || before == '\r' ||
                           ((after == '\n' || after == '\r') && suffix && !suffix_ordinary))) ||
            after == '{')
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
        for (size_t i = 0; i < count; ++i)
        {
            if (i && edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
            status = litryn_edit_validate_generated_command_boundary(
                r->source, r->syntax, p->syntax_entry, edits[i].start + edits[i].delete_length,
                edits[i].insert, edits[i].insert_length, &work, &capability);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        status =
            litryn_edit_command_batch_check(r->source, r->syntax, edits, count, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        status =
            format_map_endpoint(edits, count, prefix ? prefix_end : suffix_start, false, &post);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        const litryn_authored_edit_affinity affinity =
            prefix ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                         r->expected_length},
            edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length,
            post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition, &capability, &work);
        goto done;
    }
    unsigned char before = 0;
    unsigned char after = 0;
    if (start != 0)
    {
        status =
            litryn_edit_source_byte(r->source, r->expected_revision, start - 1, &before, &work);
    }
    if (status == LITRYN_OK && end < r->expected_length)
    {
        status = litryn_edit_source_byte(r->source, r->expected_revision, end, &after, &work);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    /* Encoding escapes only syntax-bearing input punctuation. These retained
     * punctuation joins at a newly exposed line start or Content opener have no
     * independent source proof yet; they refuse instead of re-spelling source. */
    if ((litryn_edit_format_whitespace(payload[0]) && before == '-') || after == '{')
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    work.replacement_bytes_inspected = replacement_length;
    status = litryn_edit_validate_generated_command_boundary(
        r->source, r->syntax, p->syntax_entry, end, payload, used, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        start, end, payload, used, post - start, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, &plan,
        &disposition, &capability, &work);
done:
    if (scope_bytes != 0 && scopes != local_scopes)
    {
        litryn_deallocate(allocator, scopes, scope_bytes, alignof(litryn_edit_format_scope));
    }
    if (payload_bytes != 0 && payload != local_payload)
    {
        litryn_deallocate(allocator, payload, payload_bytes, 1);
    }
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* One retained edge, expressed using the same canonical scope paths as the
 * one-Paragraph trimmer. No projected text is serialized into source. */
typedef struct splice_edge
{
    bool present, ordinary, space;
    size_t cut, unit_start, unit_end, depth;
    litryn_edit_format_scope *path;
} splice_edge;

static litryn_result splice_edge_acquire(const litryn_authored_format_range *range,
                                         const format_paragraph *p, bool prefix,
                                         litryn_edit_format_scope *scopes,
                                         litryn_edit_format_scope *path, splice_edge *edge,
                                         litryn_authored_edit_measurement *work,
                                         litryn_authored_edit_capability *capability)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    const size_t side = prefix ? 0u : 1u;
    bool endpoint = range->request.roles[side] != LITRYN_AUTHORED_SELECTION_TEXT;
    const litryn_authored_handle endpoint_owner = prefix ? r->text : range->request.last_text;
    const litryn_authored_edit_affinity affinity =
        prefix ? r->selection.start_affinity : r->selection.end_affinity;
    const litryn_authored_profile_projection *projection = p->current.projection;
    /* A span or a link on an edge's path is closed and reopened with its own header, copied by
     * document_splice_acquire. */
    litryn_result status =
        litryn_edit_format_projection_scopes(r, projection, true, scopes, work, capability);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    const size_t position = prefix ? p->start : p->end;
    size_t context = SIZE_MAX;
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(projection); ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        status = litryn_authored_profile_projection_event(projection, i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
        ++work->text_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        bool valid;
        status = format_fragment_valid(r, fragment, p->start, p->end, &valid, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!valid || fragment.kind == LITRYN_AUTHORED_TEXT_INVALID)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            return LITRYN_OK;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        const size_t a = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
        const size_t b = fragment.origin.start + fragment.origin.length - event.suppressed_suffix +
                         (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
        if (litryn_authored_handle_equal(event.owner, endpoint_owner) && a <= position &&
            position <= b && (position != a || affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT) &&
            (position != b || affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
        {
            endpoint = true;
        }
        if (prefix ? a >= position : b <= position || edge->present)
        {
            continue;
        }
        edge->present = true;
        edge->unit_start = prefix ? a : (position > a ? position : a);
        edge->unit_end = prefix ? (position < b ? position : b) : b;
        edge->cut = prefix ? edge->unit_end : edge->unit_start;
        edge->ordinary = fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                         fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
        if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
        {
            unsigned char byte;
            const size_t at = prefix ? edge->unit_end - 1 : edge->unit_start;
            status = litryn_edit_source_byte(r->source, r->expected_revision, at, &byte, work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            edge->ordinary = byte == ' ' || byte == '\t';
            edge->unit_start = at;
            edge->unit_end = at + 1;
        }
        edge->space = edge->ordinary || fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE ||
                      fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK;
        context = event.context;
    }
    if (!endpoint)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        return LITRYN_OK;
    }
    edge->path = path;
    if (edge->present)
    {
        return litryn_edit_format_projection_path(projection, scopes, context, path, &edge->depth);
    }
    return LITRYN_OK;
}

/* Borrowed current-state facts for one checked document splice. The range owns
 * its selected Paragraph projections and proves every semantic body child and
 * separator in the interval (including real marker identities). This stack value
 * borrows that range and owns only the edge scope storage. Destroy even after
 * partial acquisition; no pointer may escape into a finalized source plan.
 * Result spelling, Unicode survivor policy, post-target and publication evidence
 * belong to the individual planner, not this handoff. */
typedef struct document_splice_facts
{
    const litryn_authored_format_range *range;
    size_t first, consumed, start, end, contexts;
    splice_edge edges[2];
    litryn_edit_format_scope *storage;
    size_t scope_bytes;
    /* The spans' and links' headers of both edge paragraphs, copied once (spelling.opening of
     * each such scope points here). */
    unsigned char *headers;
    size_t header_bytes;
} document_splice_facts;

static void document_splice_destroy(litryn_allocator allocator, document_splice_facts *facts)
{
    litryn_deallocate(allocator, facts->storage, facts->scope_bytes,
                      alignof(litryn_edit_format_scope));
    litryn_deallocate(allocator, facts->headers, facts->header_bytes, 1);
}

/* Copies the headers of the spans and links in both edge paragraphs' scopes (source_header) once
 * into facts->headers, pointing each scope's spelling, and its copies on the edge paths, there. */
static litryn_result splice_headers(litryn_allocator allocator,
                                    const litryn_authored_format_range *range,
                                    document_splice_facts *facts,
                                    litryn_authored_edit_measurement *work)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    size_t total = 0;
    for (size_t pass = 0; pass < 2; ++pass)
    {
        size_t offset = 0, used = 0;
        for (size_t side = 0; side < 2; ++side)
        {
            const format_paragraph *p = &range->paragraphs[side ? range->count - 1 : 0];
            const size_t n =
                litryn_authored_profile_projection_context_count(p->current.projection);
            litryn_edit_format_scope *scopes = facts->storage + offset;
            for (size_t i = 0; i < n; ++i)
            {
                if (!scopes[i].source_header)
                {
                    continue;
                }
                const size_t length = scopes[i].spelling.opening_length;
                if (pass == 0)
                {
                    if (!litryn_edit_add_size(total, length, &total))
                    {
                        return LITRYN_ERROR_OVERFLOW;
                    }
                    continue;
                }
                const litryn_result status =
                    litryn_source_copy(r->source, r->expected_revision, scopes[i].start, length,
                                       facts->headers + used);
                work->source_bytes_copied += length;
                if (status != LITRYN_OK)
                {
                    return status;
                }
                scopes[i].spelling.opening = facts->headers + used;
                used += length;
            }
            /* The edge path holds copies of these scopes: the same headers. */
            splice_edge *edge = &facts->edges[side];
            for (size_t d = 0; pass == 1 && edge->path && d < edge->depth; ++d)
            {
                for (size_t i = 0; edge->path[d].source_header && i < n; ++i)
                {
                    if (scopes[i].source_header && scopes[i].start == edge->path[d].start)
                    {
                        edge->path[d].spelling.opening = scopes[i].spelling.opening;
                    }
                }
            }
            offset += 2 * n;
        }
        if (pass == 0 && total)
        {
            const litryn_result status =
                litryn_edit_allocate_counted(allocator, total, 1, (void **)&facts->headers, work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            facts->header_bytes = total;
        }
    }
    return LITRYN_OK;
}

static litryn_result document_splice_acquire(litryn_allocator allocator,
                                             const litryn_authored_format_range *range,
                                             document_splice_facts *facts,
                                             litryn_authored_edit_measurement *work,
                                             litryn_authored_edit_capability *capability)
{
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
    facts->range = range;
    facts->start = range->edges[0].start;
    facts->end = range->edges[1].start + range->edges[1].length;
    facts->first = range->first_owner;
    facts->consumed = range->owner_count;
    /* Marker endpoints retain their before/after distinction. An excluded marker
     * is exterior to this transaction, never an empty Text slice. */
    if (range->edge_marker[0] && range->request.roles[0] == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK)
    {
        ++facts->first;
        --facts->consumed;
        if (facts->consumed != 0)
        {
            litryn_authored_handle child;
            litryn_authored_origin origin;
            status = format_child(r->result, range->body, facts->first, &child, &origin, work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            facts->start = origin.start;
        }
    }
    if (range->edge_marker[1] && range->request.roles[1] != LITRYN_AUTHORED_SELECTION_AFTER_BLOCK &&
        facts->consumed)
    {
        --facts->consumed;
        if (facts->consumed != 0)
        {
            litryn_authored_handle child;
            litryn_authored_origin origin;
            status = format_child(r->result, range->body, facts->first + facts->consumed - 1,
                                  &child, &origin, work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            facts->end = origin.start + origin.length;
        }
    }
    if (facts->consumed == 0)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        return status;
    }
    /* Reuse complete clearing's source envelope and empty-scope barrier. Only
     * the selected first/last owner's exterior suppressed trivia is retained. */
    for (size_t i = 0; i < range->count; ++i)
    {
        size_t a;
        size_t b;
        status = litryn_edit_clear_extent(r, &range->paragraphs[i].current, true, &a, &b, work,
                                          capability);
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        if (range->paragraphs[i].body_index == facts->first)
        {
            facts->start = a;
        }
        if (range->paragraphs[i].body_index == facts->first + facts->consumed - 1)
        {
            facts->end = b;
        }
    }
    facts->contexts = 0;
    if (range->count != 0)
    {
        for (size_t side = 0; side < 2; ++side)
        {
            const format_paragraph *p = &range->paragraphs[side ? range->count - 1 : 0];
            const size_t n =
                litryn_authored_profile_projection_context_count(p->current.projection);
            if (!litryn_edit_add_size(facts->contexts, n, &facts->contexts))
            {
                status = LITRYN_ERROR_OVERFLOW;
                return status;
            }
        }
        if (facts->contexts > SIZE_MAX / (2 * sizeof(*facts->storage)))
        {
            status = LITRYN_ERROR_OVERFLOW;
            return status;
        }
        facts->scope_bytes = facts->contexts * 2 * sizeof(*facts->storage);
        status = litryn_edit_allocate_counted(allocator, facts->scope_bytes,
                                              alignof(litryn_edit_format_scope),
                                              (void **)&facts->storage, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        size_t offset = 0;
        for (size_t side = 0; side < 2; ++side)
        {
            const format_paragraph *p = &range->paragraphs[side ? range->count - 1 : 0];
            const size_t n =
                litryn_authored_profile_projection_context_count(p->current.projection);
            status = splice_edge_acquire(range, p, side == 0, facts->storage + offset,
                                         facts->storage + offset + n, &facts->edges[side], work,
                                         capability);
            if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return status;
            }
            offset += 2 * n;
        }
        status = splice_headers(allocator, range, facts, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if (facts->edges[0].present)
    {
        facts->start = facts->edges[0].cut;
    }
    if (facts->edges[1].present)
    {
        facts->end = facts->edges[1].cut;
    }
    return LITRYN_OK;
}

/* Structure is supplied by document_splice_facts; ParagraphBreak owns its
 * independent two-sided result. In particular, there is no survivor join seam,
 * inherited typing style, or bounded presentation certificate on this route. */
static litryn_result document_break_plan(litryn_allocator allocator,
                                         const litryn_authored_format_range *range,
                                         litryn_authored_edit_line_ending ending,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    litryn_authored_edit_measurement work = {0};
    if (range->count < 2 || range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    document_splice_facts facts = {0};
    unsigned char *payload = NULL;
    size_t payload_bytes = 0;
    size_t used = 0;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_result status = document_splice_acquire(allocator, range, &facts, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* Match selected Enter's existing atom policy even for fully removed middle
     * Paragraphs. Owning a complete Paragraph is not permission to consume a
     * forced-line suppression domain. The projections are already range-owned. */
    for (size_t p = 0; p < range->count; ++p)
    {
        const format_paragraph *paragraph = &range->paragraphs[p];
        const litryn_authored_profile_projection *projection = paragraph->current.projection;
        for (size_t i = 0; i < litryn_authored_profile_projection_event_count(projection); ++i)
        {
            litryn_authored_profile_event event;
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
            litryn_authored_text_fragment fragment;
            status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
            ++work.text_fragments_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const size_t a = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
            const size_t b = fragment.origin.start + fragment.origin.length -
                             event.suppressed_suffix +
                             (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
            if (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK && a < paragraph->end &&
                b > paragraph->start)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
        }
    }
    const splice_edge *left = &facts.edges[0];
    const splice_edge *right = &facts.edges[1];
    const format_paragraph *last = &range->paragraphs[range->count - 1];
    /* A link on either edge's path refuses: the break would make it two links. */
    for (size_t side = 0; side < 2; ++side)
    {
        const splice_edge *edge = &facts.edges[side];
        for (size_t i = 0; i < edge->depth; ++i)
        {
            if (edge->path[i].container)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
        }
    }
    work.document_first_owner = facts.first;
    work.document_old_owners = facts.consumed;
    /* A right vacancy is a position, not a semantic body owner. */
    work.document_new_owners = right->present || range->persistent_right ? 2u : 1u;
    if (facts.contexts > (SIZE_MAX - 32) / 9)
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    if (facts.header_bytes > (SIZE_MAX - facts.contexts * 9 - 32) / 2)
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    payload_bytes = facts.contexts * 9 + 32 + 2 * facts.header_bytes;
    status = litryn_edit_allocate_counted(allocator, payload_bytes, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < left->depth; ++i)
    {
        payload[used++] = '}';
    }
    if (!left->present)
    {
        memcpy(payload + used, "\\blankline{}", 12);
        used += 12;
    }
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_line_ending_bytes(ending, &separator, &separator_length);
    memcpy(payload + used, separator, separator_length);
    used += separator_length;
    for (size_t i = right->depth; i-- > 0;)
    {
        memcpy(payload + used, right->path[i].spelling.opening,
               right->path[i].spelling.opening_length);
        used += right->path[i].spelling.opening_length;
    }
    size_t marker_offset = SIZE_MAX;
    if (!right->present && range->persistent_right)
    {
        marker_offset = used;
        memcpy(payload + used, "\\blankline{}", 12);
        used += 12;
    }
    static const unsigned char space[] = "\\space{}";
    litryn_authored_plan_edit edits[3];
    size_t count = 0;
    if (left->ordinary)
    {
        edits[count++] = (litryn_authored_plan_edit){left->unit_start,
                                                     left->unit_end - left->unit_start, space, 8};
    }
    const size_t main_edit = count;
    edits[count++] =
        (litryn_authored_plan_edit){facts.start, facts.end - facts.start, payload, used};
    if (right->ordinary)
    {
        edits[count++] = (litryn_authored_plan_edit){right->unit_start,
                                                     right->unit_end - right->unit_start, space, 8};
    }
    if (right->present && right->depth == 0 && !right->ordinary)
    {
        status = range_break_prefix(r, facts.end, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (i && edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status = litryn_edit_validate_generated_command_boundary(
            r->source, r->syntax,
            i < main_edit ? range->paragraphs[0].syntax_entry : last->syntax_entry,
            edits[i].start + edits[i].delete_length, edits[i].insert, edits[i].insert_length, &work,
            &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    status =
        litryn_edit_command_batch_check(r->source, r->syntax, edits, count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    size_t original_post = right->unit_start;
    size_t post;
    if (!right->present && !range->persistent_right)
    {
        status = range_break_vacancy(r, last, ending, &original_post, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    status = format_map_endpoint(
        edits, count, marker_offset == SIZE_MAX ? original_post : facts.start, false, &post);
    if (status == LITRYN_OK && marker_offset != SIZE_MAX &&
        !litryn_edit_add_size(post, marker_offset, &post))
    {
        status = LITRYN_ERROR_OVERFLOW;
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length, post,
        0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, &plan, &disposition,
        &capability, &work);
    if (status == LITRYN_OK && plan && !right->present)
    {
        litryn_authored_plan_draft_get(plan)->post_selection.kind =
            range->persistent_right ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                                    : LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
done:
    document_splice_destroy(allocator, &facts);
    litryn_deallocate(allocator, payload, payload_bytes, 1);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

static litryn_result document_delete_plan(litryn_allocator allocator,
                                          const litryn_authored_format_range *range,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement)
{
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    document_splice_facts facts = {0};
    unsigned char *payload = NULL;
    size_t payload_bytes = 0;
    size_t used = 0;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_result status = document_splice_acquire(allocator, range, &facts, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    work.document_first_owner = facts.first;
    work.document_old_owners = facts.consumed;
    work.document_new_owners = 1;
    const splice_edge *edges = facts.edges;
    const size_t start = facts.start;
    const size_t end = facts.end;
    const size_t contexts = facts.contexts;
    if (contexts > (SIZE_MAX - 16) / 9)
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    if (facts.header_bytes > (SIZE_MAX - contexts * 9 - 16) / 2)
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    payload_bytes = contexts * 9 + 16 + 2 * facts.header_bytes;
    status = litryn_edit_allocate_counted(allocator, payload_bytes, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t i = 0; i < edges[0].depth; ++i)
    {
        payload[used++] = '}';
    }
    for (size_t i = edges[1].depth; i-- != 0;)
    {
        const litryn_authored_wrapper_facts spelling = edges[1].path[i].spelling;
        memcpy(payload + used, spelling.opening, spelling.opening_length);
        used += spelling.opening_length;
    }
    const bool blank = !edges[0].present && !edges[1].present;
    if (blank)
    {
        memcpy(payload, "\\blankline{}", 12);
        used = 12;
    }
    if (start == end && used == 0)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    static const unsigned char space[] = "\\space{}";
    litryn_authored_plan_edit edits[3];
    size_t count = 0;
    if (edges[0].ordinary && !edges[1].present)
    {
        edits[count++] = (litryn_authored_plan_edit){
            edges[0].unit_start, edges[0].unit_end - edges[0].unit_start, space, 8};
    }
    edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
    if (edges[1].ordinary && (!edges[0].present || edges[0].ordinary))
    {
        edits[count++] = (litryn_authored_plan_edit){
            edges[1].unit_start, edges[1].unit_end - edges[1].unit_start, space, 8};
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (i && edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    status = litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const size_t suffix_offset = used;
    for (size_t i = 0; i < count; ++i)
    {
        size_t entry = LITRYN_SYNTAX_NONE;
        for (size_t side = 0; side < 2 && range->count; ++side)
        {
            const format_paragraph *p = &range->paragraphs[side ? range->count - 1 : 0];
            const size_t at = edits[i].start + edits[i].delete_length;
            if (at >= p->current.paragraph.start &&
                at <= p->current.paragraph.start + p->current.paragraph.length)
            {
                entry = p->syntax_entry;
            }
        }
        status = litryn_edit_validate_generated_command_boundary(
            r->source, r->syntax, entry, edits[i].start + edits[i].delete_length, edits[i].insert,
            edits[i].insert_length, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    size_t post;
    status = format_map_endpoint(edits, count, start, false, &post);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!edges[0].present && !blank && !litryn_edit_add_size(post, suffix_offset, &post))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    const litryn_authored_edit_affinity affinity =
        edges[0].present ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length, post,
        0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work,
        &plan, &disposition, &capability, &work);
    if (status == LITRYN_OK && plan && blank)
    {
        litryn_authored_plan_draft_get(plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
done:
    document_splice_destroy(allocator, &facts);
    litryn_deallocate(allocator, payload, payload_bytes, 1);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

/* Payload formatting belongs to replacement. Reuse the already acquired first
 * edge's scope table; do not acquire another Paragraph or scan its body again. */
static litryn_result replacement_start_path(const document_splice_facts *facts,
                                            litryn_edit_format_scope *path, size_t *depth,
                                            litryn_authored_edit_measurement *work)
{
    const litryn_authored_format_range *range = facts->range;
    const format_paragraph *p = &range->paragraphs[0];
    const litryn_authored_profile_projection *projection = p->current.projection;
    size_t context = SIZE_MAX;
    for (size_t i = 0; i < litryn_authored_profile_projection_event_count(projection); ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        litryn_result status = litryn_authored_profile_projection_event(projection, i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
        ++work->text_fragments_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        const size_t b = fragment.origin.start + fragment.origin.length - event.suppressed_suffix +
                         (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
        /* First selected content supplies the path. At a Paragraph-end Text
         * boundary there is no selected scalar on that side; retain that exact
         * endpoint Text's path rather than borrowing the next Paragraph's marks. */
        if (litryn_authored_handle_equal(event.owner, range->request.first.text))
        {
            context = event.context;
        }
        if (b > p->start)
        {
            context = event.context;
            break;
        }
    }
    return litryn_edit_format_projection_path(projection, facts->storage, context, path, depth);
}

static litryn_result document_replace_plan(litryn_allocator allocator,
                                           const litryn_authored_format_range *range,
                                           const void *replacement, size_t replacement_length,
                                           litryn_authored_text_edit_plan **out_plan,
                                           litryn_authored_edit_disposition *out_disposition,
                                           litryn_authored_edit_capability *out_capability,
                                           litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || range == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        (replacement_length && replacement == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    bool horizontal;
    if (!replacement_length || range->count < 2 ||
        range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
        range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT ||
        !litryn_edit_replacement_valid(replacement, replacement_length, &horizontal))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_REPLACEMENT, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const litryn_authored_paragraph_text_request *r = &range->request.first;
    document_splice_facts facts = {0};
    litryn_edit_format_scope *inherited = NULL;
    unsigned char *payload = NULL;
    size_t scope_bytes = 0;
    size_t payload_bytes = 0;
    size_t depth = 0;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_result status = document_splice_acquire(allocator, range, &facts, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    work.document_first_owner = facts.first;
    work.document_old_owners = facts.consumed;
    work.document_new_owners = 1;
    work.replacement_bytes_inspected = replacement_length;
    const size_t nc =
        litryn_authored_profile_projection_context_count(range->paragraphs[0].current.projection);
    /* The shared acquisition already checked this bound for twice these scopes. */
    scope_bytes = nc * sizeof(*inherited);
    status = litryn_edit_allocate_counted(allocator, scope_bytes, alignof(litryn_edit_format_scope),
                                          (void **)&inherited, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    status = replacement_start_path(&facts, inherited, &depth, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    const splice_edge *left = &facts.edges[0];
    const splice_edge *right = &facts.edges[1];
    if ((((const unsigned char *)replacement)[0] == '\n' && left->ordinary) ||
        (((const unsigned char *)replacement)[replacement_length - 1] == '\n' && right->present))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        goto done;
    }
    size_t common = 0;
    while (common < left->depth && common < depth &&
           left->path[left->depth - common - 1].start == inherited[depth - common - 1].start)
    {
        ++common;
    }
    size_t encoded = 1;
    bool pipe = false;
    status = litryn_edit_pipe(range->request.first.syntax, range->request.first.selection.start,
                              replacement, replacement_length, &pipe, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!litryn_edit_encode_literal(NULL, &encoded, replacement, replacement_length,
                                    !left->present || left->space, !right->present || right->space,
                                    pipe) ||
        facts.contexts > (SIZE_MAX - 16) / 18 || facts.header_bytes > SIZE_MAX / 2 ||
        !litryn_edit_add_size(encoded, facts.contexts * 18 + 16, &payload_bytes) ||
        !litryn_edit_add_size(payload_bytes, 2 * facts.header_bytes, &payload_bytes))
    {
        status = LITRYN_ERROR_OVERFLOW;
        goto done;
    }
    status = litryn_edit_allocate_counted(allocator, payload_bytes, 1, (void **)&payload, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    size_t used = 0;
    for (size_t i = common; i < left->depth; ++i)
    {
        payload[used++] = '}';
    }
    for (size_t i = depth - common; i-- != 0;)
    {
        memcpy(payload + used, inherited[i].spelling.opening, inherited[i].spelling.opening_length);
        used += inherited[i].spelling.opening_length;
    }
    (void)litryn_edit_encode_literal(payload, &used, replacement, replacement_length,
                                     !left->present || left->space, !right->present || right->space,
                                     pipe);
    const size_t payload_end = used;
    for (size_t i = 0; i < depth; ++i)
    {
        payload[used++] = '}';
    }
    for (size_t i = right->depth; i-- != 0;)
    {
        memcpy(payload + used, right->path[i].spelling.opening,
               right->path[i].spelling.opening_length);
        used += right->path[i].spelling.opening_length;
    }
    litryn_authored_plan_edit edit = {facts.start, facts.end - facts.start, payload, used};
    status = litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    status = litryn_edit_validate_generated_command_boundary(
        r->source, r->syntax, range->paragraphs[range->count - 1].syntax_entry,
        edit.start + edit.delete_length, payload, used, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* The finalizer owns the encoded payload and maps this content-side offset;
     * no intermediate deletion caret or marker is constructed. */
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edit.start, edit.start + edit.delete_length, edit.insert, edit.insert_length, payload_end,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, &plan, &disposition, &capability, &work);
done:
    document_splice_destroy(allocator, &facts);
    litryn_deallocate(allocator, inherited, scope_bytes, alignof(litryn_edit_format_scope));
    litryn_deallocate(allocator, payload, payload_bytes, 1);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    *out_plan = plan;
    *out_disposition = disposition;
    *out_capability = capability;
    if (out_measurement != NULL)
    {
        *out_measurement = work;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_range_replace_plan(litryn_allocator allocator,
                                                 const litryn_authored_format_range *range,
                                                 const void *replacement, size_t replacement_length,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (range && range->paragraph_scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    if (range != NULL && !litryn_authored_handle_equal(range->request.first.paragraph,
                                                       range->request.last_paragraph))
    {
        return document_replace_plan(allocator, range, replacement, replacement_length, out_plan,
                                     out_disposition, out_capability, out_measurement);
    }
    return range_text_plan(allocator, range, replacement, replacement_length, RANGE_TEXT_REPLACE,
                           LITRYN_AUTHORED_EDIT_LINE_LF, out_plan, out_disposition, out_capability,
                           out_measurement);
}

litryn_result litryn_authored_range_delete_plan(litryn_allocator allocator,
                                                const litryn_authored_format_range *range,
                                                litryn_authored_text_edit_plan **out_plan,
                                                litryn_authored_edit_disposition *out_disposition,
                                                litryn_authored_edit_capability *out_capability,
                                                litryn_authored_edit_measurement *out_measurement)
{
    if (range && range->paragraph_scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    /* A scoped native range has persistent empty results, including a single
     * completely selected Paragraph. Root EditorView clearing keeps its separate
     * structural endpoint route. Reuse the checked document splice envelope. */
    const bool complete_scoped =
        range && range->persistent_right && range->count == 1 &&
        range->paragraphs[0].start == range->paragraphs[0].current.visible_start &&
        range->paragraphs[0].end == range->paragraphs[0].current.visible_end;
    if (range != NULL && (complete_scoped ||
                          !litryn_authored_handle_equal(range->request.first.paragraph,
                                                        range->request.last_paragraph) ||
                          range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT ||
                          range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT))
    {
        if (!litryn_allocator_is_valid(allocator) || out_plan == NULL || out_disposition == NULL ||
            out_capability == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return document_delete_plan(allocator, range, out_plan, out_disposition, out_capability,
                                    out_measurement);
    }
    return range_text_plan(allocator, range, NULL, 0, RANGE_TEXT_DELETE,
                           LITRYN_AUTHORED_EDIT_LINE_LF, out_plan, out_disposition, out_capability,
                           out_measurement);
}

litryn_result litryn_authored_range_paragraph_break_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    litryn_authored_edit_line_ending ending, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (range && range->paragraph_scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    if (ending < LITRYN_AUTHORED_EDIT_LINE_LF || ending > LITRYN_AUTHORED_EDIT_LINE_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (range != NULL && !litryn_authored_handle_equal(range->request.first.paragraph,
                                                       range->request.last_paragraph))
    {
        if (!litryn_allocator_is_valid(allocator) || out_plan == NULL || out_disposition == NULL ||
            out_capability == NULL)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        return document_break_plan(allocator, range, ending, out_plan, out_disposition,
                                   out_capability, out_measurement);
    }
    return range_text_plan(allocator, range, NULL, 0, RANGE_TEXT_PARAGRAPH_BREAK, ending, out_plan,
                           out_disposition, out_capability, out_measurement);
}

static litryn_result format_range_plan(litryn_allocator allocator,
                                       const litryn_authored_format_range *range,
                                       litryn_authored_wrapper_kind kind,
                                       litryn_authored_edit_wrapper_state state,
                                       const litryn_authored_wrapper_facts *named,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    if (range && range->paragraph_scope)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }

    litryn_authored_wrapper_facts spelling;
    if (!litryn_allocator_is_valid(allocator) || range == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        (!named && !litryn_authored_wrapper_description(kind, &spelling)) ||
        state < LITRYN_AUTHORED_EDIT_WRAPPER_OFF || state > LITRYN_AUTHORED_EDIT_WRAPPER_ON)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (named)
    {
        spelling = *named;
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
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_plan_edit local_edits[8];
    litryn_authored_plan_edit *edits = local_edits;
    unsigned char local_payload[256];
    unsigned char *payload = local_payload;
    litryn_edit_format_scope local_scopes[24];
    litryn_edit_format_scope *scopes = local_scopes;
    size_t edit_bytes = 0;
    size_t payload_bytes = 0;
    size_t scope_bytes = 0;
    size_t count = 0;
    size_t used = 0;
    size_t events = 0;
    size_t contexts = 0;
    size_t max_contexts = 0;
    bool endpoints[2] = {range->request.roles[0] != LITRYN_AUTHORED_SELECTION_TEXT,
                         range->request.roles[1] != LITRYN_AUTHORED_SELECTION_TEXT};
    const size_t selection_end = r->selection.start + r->selection.length;
    for (size_t p = 0; p < range->count; ++p)
    {
        const litryn_authored_profile_projection *projection =
            range->paragraphs[p].current.projection;
        const size_t c = litryn_authored_profile_projection_context_count(projection);
        if (!litryn_edit_add_size(contexts, c, &contexts) ||
            !litryn_edit_add_size(
                events, litryn_authored_profile_projection_event_count(projection), &events))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        if (c > max_contexts)
        {
            max_contexts = c;
        }
    }
    /* OFF reopens a span inside the wrapper it takes away with the span's own header: its bytes,
     * copied once, and room for them twice in the boundary payloads. */
    size_t span_bytes = 0;
    for (size_t p = 0; state == LITRYN_AUTHORED_EDIT_WRAPPER_OFF && p < range->count; ++p)
    {
        const litryn_authored_profile_projection *projection =
            range->paragraphs[p].current.projection;
        for (size_t i = 1; i < litryn_authored_profile_projection_context_count(projection); ++i)
        {
            litryn_authored_profile_context scope;
            status = litryn_authored_profile_projection_context(projection, i, &scope);
            ++work.profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (scope.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE && scope.has_whole_origin &&
                scope.has_open_origin && scope.open_origin.start >= scope.whole_origin.start &&
                !litryn_edit_add_size(span_bytes,
                                      scope.open_origin.start + 1 - scope.whole_origin.start,
                                      &span_bytes))
            {
                return LITRYN_ERROR_OVERFLOW;
            }
        }
    }
    size_t capacity;
    if (!litryn_edit_add_size(events, contexts, &capacity) || capacity > SIZE_MAX / 64 ||
        max_contexts > SIZE_MAX / (3 * sizeof(litryn_edit_format_scope)) ||
        capacity > SIZE_MAX / (2 * sizeof(litryn_authored_plan_edit)) ||
        span_bytes > (SIZE_MAX - capacity * 64) / 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (capacity * 2 > 8)
    {
        edit_bytes = capacity * 2 * sizeof(*edits);
        status = litryn_edit_allocate_counted(
            allocator, edit_bytes, alignof(litryn_authored_plan_edit), (void **)&edits, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (capacity * 64 + 3 * span_bytes > sizeof(local_payload))
    {
        payload_bytes = capacity * 64 + 3 * span_bytes;
        status =
            litryn_edit_allocate_counted(allocator, payload_bytes, 1, (void **)&payload, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    /* The spans' copied headers, after the boundary payloads' room. */
    unsigned char *const headers = payload + capacity * 64 + 2 * span_bytes;
    size_t headers_used = 0;
    if (max_contexts > 8)
    {
        scope_bytes = max_contexts * 3 * sizeof(*scopes);
        status = litryn_edit_allocate_counted(
            allocator, scope_bytes, alignof(litryn_edit_format_scope), (void **)&scopes, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    for (size_t p = 0; p < range->count; ++p)
    {
        const format_paragraph *paragraph = &range->paragraphs[p];
        const litryn_authored_profile_projection *projection = paragraph->current.projection;
        const size_t nc = litryn_authored_profile_projection_context_count(projection);
        const size_t ne = litryn_authored_profile_projection_event_count(projection);
        size_t first_context = SIZE_MAX;
        size_t last_context = SIZE_MAX;
        bool change = false;
        const size_t before = count;
        status =
            litryn_edit_format_projection_scopes(r, projection, false, scopes, &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        litryn_authored_handle previous = litryn_authored_handle_null();
        size_t previous_context = SIZE_MAX;
        for (size_t i = 0; i < ne; ++i)
        {
            litryn_authored_profile_event event;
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
            litryn_authored_text_fragment fragment;
            status = litryn_authored_profile_projection_fragment(projection, i, &fragment);
            ++work.text_fragments_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            bool valid;
            status =
                format_fragment_valid(r, fragment, paragraph->start, paragraph->end, &valid, &work);
            if (status != LITRYN_OK || !valid)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
            const size_t a = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
            const size_t b = fragment.origin.start + fragment.origin.length -
                             event.suppressed_suffix +
                             (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
            for (size_t side = 0; side < 2; ++side)
            {
                const size_t position = side == 0 ? r->selection.start : selection_end;
                const litryn_authored_handle owner = side == 0 ? r->text : range->request.last_text;
                const litryn_authored_edit_affinity affinity =
                    side == 0 ? r->selection.start_affinity : r->selection.end_affinity;
                const bool literal_interior =
                    fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES &&
                    position > fragment.origin.start + event.suppressed_prefix &&
                    position <
                        fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
                if (litryn_authored_handle_equal(event.owner, owner) &&
                    (literal_interior || position == a || position == b) && a <= position &&
                    position <= b && a < b &&
                    (position != a || affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT) &&
                    (position != b || affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
                {
                    endpoints[side] = true;
                }
            }
            if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length ||
                a >= paragraph->end || b <= paragraph->start)
            {
                continue;
            }
            if (fragment.kind == LITRYN_AUTHORED_TEXT_HARD_BREAK ||
                fragment.kind == LITRYN_AUTHORED_TEXT_INVALID)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
            if (first_context == SIZE_MAX)
            {
                first_context = event.context;
            }
            last_context = event.context;
            scopes[event.context].selected = true;
            litryn_authored_profile_context context;
            status =
                litryn_authored_profile_projection_context(projection, event.context, &context);
            ++work.profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const bool effective = litryn_edit_format_effective(context, kind);
            if (!named && effective == (state == LITRYN_AUTHORED_EDIT_WRAPPER_ON))
            {
                previous = litryn_authored_handle_null();
                continue;
            }
            if (!named && effective)
            {
                /* OFF where a `\\format` or `\\block` sets the mark (`font-weight: 700`,
                 * `italic: true`) and no wrapper of the kind does: removing wrappers would leave
                 * it, so only an edit of that scope could. */
                bool wrapped = false;
                for (size_t c = event.context; c != LITRYN_AUTHORED_PROFILE_INDEX_NONE && !wrapped;)
                {
                    litryn_authored_profile_context around;
                    status = litryn_authored_profile_projection_context(projection, c, &around);
                    ++work.profile_contexts_inspected;
                    if (status != LITRYN_OK)
                    {
                        goto done;
                    }
                    if (around.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH)
                    {
                        break;
                    }
                    wrapped = litryn_edit_format_marks(&scopes[c], kind);
                    if (around.parent >= c)
                    {
                        status = LITRYN_ERROR_INVALID_ARGUMENT;
                        goto done;
                    }
                    c = around.parent;
                }
                if (!wrapped)
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
                    goto done;
                }
            }
            change = true;
            if (state == LITRYN_AUTHORED_EDIT_WRAPPER_ON)
            {
                const size_t start = a < paragraph->start ? paragraph->start : a;
                const size_t end = b > paragraph->end ? paragraph->end : b;
                if (count > before && litryn_authored_handle_equal(event.owner, previous) &&
                    previous_context == event.context && edits[count - 1].start == start)
                {
                    edits[count - 1].start = end;
                }
                else
                {
                    edits[count++] =
                        (litryn_authored_plan_edit){.start = start,
                                                    .insert = spelling.opening,
                                                    .insert_length = spelling.opening_length};
                    edits[count++] = (litryn_authored_plan_edit){
                        .start = end, .insert = (const unsigned char *)"}", .insert_length = 1};
                }
                previous = event.owner;
                previous_context = event.context;
            }
        }
        if (!change)
        {
            continue;
        }
        /* Propagate selected contributions once through the context tree.
         * Empty scopes have no selected content and are never normalized away. */
        for (size_t i = nc; i-- > 1;)
        {
            litryn_authored_profile_context context;
            status = litryn_authored_profile_projection_context(projection, i, &context);
            ++work.profile_contexts_inspected;
            if (status != LITRYN_OK)
            {
                goto done;
            }
            if (context.parent >= i)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
                goto done;
            }
            scopes[context.parent].selected |= scopes[i].selected;
        }
        if (state == LITRYN_AUTHORED_EDIT_WRAPPER_OFF)
        {
            /* A span inside the wrapper taken away is closed and reopened with its own header,
             * as a fixed scope is with its spelling (EDITING "Formatting"). One whose header the
             * span planners do not admit (a line break, a comment) stays unspelled, and refuses. */
            for (size_t i = 1; i < nc; ++i)
            {
                litryn_authored_profile_context context;
                status = litryn_authored_profile_projection_context(projection, i, &context);
                ++work.profile_contexts_inspected;
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                bool span = false;
                size_t header_end = 0;
                litryn_authored_edit_capability header = LITRYN_AUTHORED_EDIT_CAPABLE;
                if (scopes[i].spelling.opening == NULL && !scopes[i].container &&
                    context.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
                {
                    status = litryn_edit_span_scope_header(r, context, &span, &header_end, NULL,
                                                           &work, &header);
                }
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                const size_t length = span ? header_end - context.whole_origin.start : 0;
                /* The header as sized above, through its open delimiter. */
                if (!span || header != LITRYN_AUTHORED_EDIT_CAPABLE || !context.has_open_origin ||
                    header_end != context.open_origin.start + 1 ||
                    length > span_bytes - headers_used)
                {
                    continue;
                }
                status =
                    litryn_source_copy(r->source, r->expected_revision, context.whole_origin.start,
                                       length, headers + headers_used);
                work.source_bytes_copied += length;
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                const bool selected = scopes[i].selected;
                scopes[i] = (litryn_edit_format_scope){
                    .start = context.whole_origin.start,
                    .open_end = header_end,
                    .close = context.close_origin.start,
                    .end = context.close_origin.start + 1,
                    .spelling = {.opening = headers + headers_used, .opening_length = length},
                    .selected = selected,
                    .source_header = true};
                headers_used += length;
            }
            litryn_authored_plan_edit boundary[2];
            for (size_t side = 0; side < 2; ++side)
            {
                size_t depth;
                litryn_edit_format_scope *path = scopes + max_contexts;
                status = litryn_edit_format_projection_path(
                    projection, scopes, side == 0 ? first_context : last_context, path, &depth);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                /* A scope inside the wrapper turned off that could not be reopened: a container,
                 * or a span whose header holds a line break or a comment. */
                if (!litryn_edit_format_split_supported(path, depth, kind))
                {
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                    goto done;
                }
                litryn_edit_format_split_boundary(path, depth, kind,
                                                  side == 0 ? paragraph->start : paragraph->end,
                                                  side == 0, payload + used, &boundary[side]);
                used += boundary[side].insert_length;
                if (boundary[side].delete_length != 0 || boundary[side].insert_length != 0)
                {
                    edits[count++] = boundary[side];
                }
            }
            for (size_t i = 1; i < nc; ++i)
            {
                const litryn_edit_format_scope scope = scopes[i];
                if (!litryn_edit_format_marks(&scope, kind) || !scope.selected)
                {
                    continue;
                }
                if (scope.start >= paragraph->start && scope.open_end <= paragraph->end)
                {
                    edits[count++] = (litryn_authored_plan_edit){
                        .start = scope.start, .delete_length = scope.open_end - scope.start};
                }
                if (scope.close >= paragraph->start && scope.end <= paragraph->end)
                {
                    edits[count++] = (litryn_authored_plan_edit){
                        .start = scope.close, .delete_length = scope.end - scope.close};
                }
            }
        }
    }
    if (!endpoints[0] || !endpoints[1])
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    format_edits_order(edits, count);
    /* Coalesce adjacent removed delimiters before proving prospective joins. */
    size_t normalized = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_authored_plan_edit *previous = normalized == 0 ? NULL : &edits[normalized - 1];
        if (previous != NULL && previous->start + previous->delete_length == edits[i].start &&
            previous->insert_length == 0 && edits[i].insert_length == 0)
        {
            previous->delete_length += edits[i].delete_length;
        }
        else
        {
            if (previous != NULL && (previous->start == edits[i].start ||
                                     previous->start + previous->delete_length > edits[i].start))
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            edits[normalized++] = edits[i];
        }
    }
    count = normalized;
    bool end_shield = false;
    for (size_t i = 0; i < count; ++i)
    {
        bool terminate;
        status = litryn_edit_command_join(r->source, r->syntax, edits, count, i, &terminate, &work,
                                          &capability);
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
            end_shield |= edits[i].start == selection_end;
        }
    }
    bool start_comment_shield = false;
    for (size_t i = 0; i < count; ++i)
    {
        bool shield;
        status = litryn_edit_comment_join(r->source, r->syntax, edits, count, i, &shield, &work,
                                          &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (shield)
        {
            edits[i].insert = (const unsigned char *)"\\";
            edits[i].insert_length = 1;
            start_comment_shield |= edits[i].start + edits[i].delete_length == r->selection.start;
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        unsigned char left = 0;
        unsigned char right = 0;
        if (edit.start != 0)
        {
            status = litryn_edit_source_byte(r->source, r->expected_revision, edit.start - 1, &left,
                                             &work);
        }
        if (status == LITRYN_OK && edit.start + edit.delete_length < r->expected_length)
        {
            status = litryn_edit_source_byte(r->source, r->expected_revision,
                                             edit.start + edit.delete_length, &right, &work);
        }
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if ((edit.insert_length == 0 &&
             (litryn_edit_format_joined_punctuation(left, right) ||
              (right == '-' &&
               (left == 0 || left == '{' || litryn_edit_format_whitespace(left))))) ||
            (edit.insert_length != 0 && right == '{'))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
    }
    size_t post_start;
    size_t post_end;
    status =
        format_map_endpoint(edits, count, r->selection.start,
                            range->request.roles[0] != LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK &&
                                range->request.roles[0] != LITRYN_AUTHORED_SELECTION_EMPTY_BLOCK,
                            &post_start);
    if (status == LITRYN_OK)
    {
        status = format_map_endpoint(edits, count, selection_end,
                                     end_shield || range->request.roles[1] ==
                                                       LITRYN_AUTHORED_SELECTION_AFTER_BLOCK,
                                     &post_end);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (start_comment_shield)
    {
        --post_start;
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, count == 0 ? r->selection.start : edits[0].start,
        count == 0 ? selection_end : edits[count - 1].start + edits[count - 1].delete_length,
        post_start, post_end - post_start, r->selection.start_affinity, r->selection.end_affinity,
        range->request.roles[0], range->request.roles[1], work, out_plan, out_disposition,
        out_capability, out_measurement);
done:
    if (edit_bytes != 0 && edits != local_edits)
    {
        litryn_deallocate(allocator, edits, edit_bytes, alignof(litryn_authored_plan_edit));
    }
    if (payload_bytes != 0 && payload != local_payload)
    {
        litryn_deallocate(allocator, payload, payload_bytes, 1);
    }
    if (scope_bytes != 0 && scopes != local_scopes)
    {
        litryn_deallocate(allocator, scopes, scope_bytes, alignof(litryn_edit_format_scope));
    }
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

litryn_result litryn_authored_format_range_plan(litryn_allocator allocator,
                                                const litryn_authored_format_range *range,
                                                litryn_authored_wrapper_kind kind,
                                                litryn_authored_edit_wrapper_state state,
                                                litryn_authored_text_edit_plan **out_plan,
                                                litryn_authored_edit_disposition *out_disposition,
                                                litryn_authored_edit_capability *out_capability,
                                                litryn_authored_edit_measurement *out_measurement)
{
    return format_range_plan(allocator, range, kind, state, NULL, out_plan, out_disposition,
                             out_capability, out_measurement);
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

litryn_result litryn_authored_named_style_range_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    const unsigned char *name, size_t length, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!style_name_valid(name, length))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_spelling opening;
    litryn_spelling_init(&opening, allocator);
    litryn_result status = litryn_spelling_add(&opening, "\\format(");
    status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
    status = status == LITRYN_OK ? litryn_spelling_add(&opening, "){") : status;
    if (status == LITRYN_OK)
    {
        const litryn_authored_wrapper_facts spelling = {
            .opening = (const unsigned char *)opening.bytes, .opening_length = opening.length};
        /* Named formatting is an explicit inner contribution, not a toggle of the
         * fixed Strong/Emphasis masks. Batch finalization owns a copy of the spelling. */
        status = format_range_plan(allocator, range, LITRYN_AUTHORED_WRAPPER_STRONG,
                                   LITRYN_AUTHORED_EDIT_WRAPPER_ON, &spelling, out_plan,
                                   out_disposition, out_capability, out_measurement);
    }
    litryn_spelling_destroy(&opening);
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
        litryn_authored_handle child;
        litryn_authored_node_info child_info;
        status = litryn_authored_result_child(result, body, k, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(result, child, &child_info);
        }
        work->authored_records_inspected += 2;
        *out = status == LITRYN_OK && child_info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
    }
    return status;
}

/* The source extent of the paragraph [from, to) when it is one of several in a \block or \format
 * body (its paragraphs are transparent flow in the root Paragraph holding it): in the innermost
 * such body holding the whole range, from the separator before it (or the body's opening brace)
 * to the separator after it (or the closing brace). `*out_found` is false where no body holding
 * the range has a separator: the root Paragraph is the paragraph. A separator inside the range
 * is not one paragraph: `*out_capability` refuses. */
static litryn_result body_paragraph_extent(const litryn_authored_paragraph_text_request *r,
                                           litryn_authored_handle paragraph, size_t from, size_t to,
                                           bool *out_found, size_t *out_start, size_t *out_end,
                                           litryn_authored_edit_capability *out_capability,
                                           litryn_authored_edit_measurement *work)
{
    *out_found = false;
    litryn_authored_handle owner = paragraph;
    litryn_authored_handle found = litryn_authored_handle_null();
    litryn_result status = LITRYN_OK;
    for (size_t depth = 0; depth < 64; ++depth)
    {
        litryn_authored_handle ci, cj;
        size_t i = 0, j = 0;
        status = flow_child(r->result, owner, from, &ci, &i, work);
        if (status == LITRYN_OK)
        {
            status = flow_child(r->result, owner, to - 1, &cj, &j, work);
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
    status = flow_child(r->result, found, from, &ci, &i, work);
    if (status == LITRYN_OK)
    {
        status = flow_child(r->result, found, to - 1, &cj, &j, work);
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
    for (size_t k = 0; status == LITRYN_OK && k < info.child_count; ++k)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info child_info;
        status = format_child(r->result, found, k, &child, &whole, work);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &child_info);
        }
        ++work->authored_records_inspected;
        if (status != LITRYN_OK || child_info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        if (whole.source_entry || (k >= i && k <= j))
        {
            *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            return LITRYN_OK;
        }
        if (k < i)
        {
            start = whole.start + whole.length;
        }
        else
        {
            end = whole.start;
            break;
        }
    }
    if (status == LITRYN_OK)
    {
        *out_found = start < end && start <= from && to <= end;
        *out_start = start;
        *out_end = end;
        if (!*out_found)
        {
            *out_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
    }
    return status;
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
    while (at > start)
    {
        unsigned char byte;
        litryn_result status =
            litryn_source_copy(r->source, r->expected_revision, at - 1, 1, &byte);
        ++work->context_bytes_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != '\n' && byte != '\r' && byte != ' ' && byte != '\t')
        {
            break;
        }
        size_t leaf;
        status = litryn_edit_leaf_at(r->syntax, at - 1, &leaf, work);
        if (status != LITRYN_OK)
        {
            return status;
        }
        const litryn_syntax_record *record = litryn_syntax_record_at(r->syntax, leaf);
        if (!record || record->type != LITRYN_SYNTAX_RECORD_NODE ||
            (record->as.node.kind != LITRYN_SYNTAX_TRIVIA &&
             record->as.node.kind != LITRYN_SYNTAX_SPACE &&
             record->as.node.kind != LITRYN_SYNTAX_SOFT_NEWLINE))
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

/* A list item's or caption's new paragraph style: its own `style:` option (LANGUAGE §6),
 * written first in its options, spaced as they are (`\\item(style: lead, align: end)`), or as
 * its one option after its name (`\\caption(style:lead)`). An existing one is replaced in place
 * by the caller. */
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
    size_t at;
    if (arguments.length)
    {
        /* Spaced when the options it goes before are: a colon followed by a space. */
        bool spaced = false;
        unsigned char list[256];
        const size_t read = arguments.length < sizeof(list) ? arguments.length : sizeof(list);
        status = litryn_source_copy(r->source, r->expected_revision, arguments.start, read, list);
        if (status != LITRYN_OK)
        {
            return status;
        }
        work.context_bytes_inspected += read;
        for (size_t i = 0; i + 1 < read && !spaced; ++i)
        {
            spaced = list[i] == ':' && list[i + 1] == ' ';
        }
        static const char spaced_key[] = "style: ", key[] = "style:";
        status = litryn_spelling_add(&opening, spaced ? spaced_key : key);
        status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
        status = status == LITRYN_OK ? litryn_spelling_add(&opening, spaced ? ", " : ",") : status;
        at = arguments.start + 1;
    }
    else
    {
        status = litryn_spelling_add(&opening, "(style:");
        status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
        status = status == LITRYN_OK ? litryn_spelling_add(&opening, ")") : status;
        at = call.start + call.length;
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
    if (range->composition_only)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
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
        status = format_map_endpoint(&edit, equal ? 0 : 1, r->selection.start, false, &post);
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
            status = litryn_spelling_append(&opening, name, length);
            status = status == LITRYN_OK ? litryn_spelling_add(&opening, ",") : status;
            if (status == LITRYN_OK)
            {
                const litryn_authored_plan_edit edit = {
                    origin.start + 1, 0, (const unsigned char *)opening.bytes, opening.length};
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
    litryn_authored_origin whole = p->current.paragraph;
    /* A paragraph among others in a \block or \format body (one round several paragraphs) is
     * the extent between its separators there: the new scope goes inside that body, round this
     * paragraph alone, and its siblings keep their style. */
    bool inner = false;
    size_t inner_start = 0, inner_end = 0;
    litryn_authored_edit_capability extent = LITRYN_AUTHORED_EDIT_CAPABLE;
    status = body_paragraph_extent(r, p->owner, p->start, p->end, &inner, &inner_start, &inner_end,
                                   &extent, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (extent != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(extent, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    if (inner)
    {
        whole.start = inner_start;
        whole.length = inner_end - inner_start;
    }
    size_t end;
    bool comment;
    status = paragraph_closer(r, whole.start, whole.start + whole.length, &end, &comment, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_spelling opening;
    litryn_spelling_init(&opening, allocator);
    status = litryn_spelling_add(&opening, "\\block(");
    status = status == LITRYN_OK ? litryn_spelling_append(&opening, name, length) : status;
    status = status == LITRYN_OK ? litryn_spelling_add(&opening, "){") : status;
    const litryn_authored_plan_edit edits[] = {
        {.start = whole.start,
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
            edits, 2, whole.start, end, post, r->selection.length, r->selection.start_affinity,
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

litryn_result litryn_authored_paragraph_header_range_plan(
    litryn_allocator allocator, const litryn_authored_format_range *range,
    const litryn_authored_paragraph_header *header, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !range || !header || header->count > 2 ||
        (header->opening_length && !header->opening) ||
        (range->paragraph_scope ? header->opening_length != 0 : header->count != 0) || !out_plan ||
        !out_disposition || !out_capability)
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
    if (range->paragraph_scope)
    {
        litryn_authored_node_info scope;
        status = litryn_authored_result_node(r->result, range->scope_owner, &scope);
        if (status != LITRYN_OK)
        {
            return status;
        }
        litryn_authored_origin arguments = {0};
        litryn_authored_origin name = {0};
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
        if (arguments.length < 2 && !listless)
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
             * option goes: options are omitted, never written empty. */
            const bool whole = edits[i].start == arguments.start &&
                               edits[i].delete_length == arguments.length &&
                               edits[i].insert_length == 0;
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
        if (count)
        {
            first = edits[0].start;
            end = edits[count - 1].start + edits[count - 1].delete_length;
        }
    }
    else if (header->opening_length)
    {
        const size_t opening = header->opening_length;
        const litryn_authored_origin whole = p->current.paragraph;
        first = whole.start;
        bool comment;
        status =
            paragraph_closer(r, whole.start, whole.start + whole.length, &end, &comment, &work);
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
