/* Breaks across a range: an anchored object broken, deleted or typed beside, a container
 * deleted, a container or caption broken. */
#include "authored_edit.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include <string.h>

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
    static const unsigned char blank[] = "\\blankline" LITRYN_EDIT_NAME_END;
    unsigned char payload[2 * 2 + 256 + sizeof(blank) +
                          8]; /* 256: litryn_edit_range_break_indent's BREAK_HEADER. */
    size_t used = 0;
    size_t indent = interior_start;
    litryn_result status = LITRYN_OK;
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_range_break_indent(r, interior_start, &indent, &work);
    }
    const bool at_start = from <= interior_start;
    const bool at_end = to >= interior_end;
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
    litryn_authored_plan_edit edit = {from, to - from, payload, used};
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* Only markers, line ends and the copied indent's blanks: every atom is the planner's. */
        size_t end = used;
        size_t caret = post - from;
        status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                               &edit, 1, 0, payload, 0, &end, &caret, &work);
        post = from + caret;
    }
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
    size_t from = r->selection.start;
    size_t to = from + r->selection.length;
    /* Down from the scope through its Paragraph, \block and \format bodies and native scopes to
     * the Content whose children hold the range's ends apart, or the one object it is. */
    litryn_authored_handle owner = scope.content;
    litryn_authored_handle ci;
    litryn_authored_handle cj;
    size_t i = 0;
    size_t j = 0;
    bool plain = true;
    for (size_t depth = 0;; ++depth)
    {
        if (depth == 64)
        {
            return LITRYN_OK;
        }
        status = litryn_edit_range_flow_child(r->result, owner, from, &ci, &i, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_flow_child(r->result, owner, to - 1, &cj, &j, &work);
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
            (construct.complete && (litryn_authored_core_note(construct.core_form) ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_REF ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_PAGE_NUMBER ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_PAGE_COUNT ||
                                    construct.core_form == LITRYN_AUTHORED_CORE_TODAY)))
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
        status = litryn_edit_range_format_child(r->result, owner, k, &child, &whole, &work);
        if (status != LITRYN_OK || whole.source_entry)
        {
            return status;
        }
        bool object = false;
        status = litryn_edit_range_anchored_inline(r, child, &object, &work);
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
                         litryn_authored_core_note(construct.core_form);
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
        status = litryn_edit_range_flow_text(r->result, child, &clean, &work);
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
            status = litryn_edit_range_flow_cut(r, child, from, &cut, &work);
        }
        if (status == LITRYN_OK && cut && k == j && to < whole.start + whole.length)
        {
            status = litryn_edit_range_flow_cut(r, child, to, &cut, &work);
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
    size_t interior_start = SIZE_MAX;
    size_t interior_end = SIZE_MAX;
    bool neighbour = false;
    for (size_t k = i + 1; status == LITRYN_OK && interior_start == SIZE_MAX && k-- > 0;)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info info;
        status = litryn_edit_range_format_child(r->result, owner, k, &child, &whole, &work);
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
        status = litryn_edit_range_format_child(r->result, owner, k, &child, &whole, &work);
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
    /* All of its paragraph: an empty paragraph stays, `\blankline`, as the flow planner leaves
     * one; never the story's only text. */
    const bool whole = from <= interior_start && to >= interior_end;
    unsigned char left = 0;
    unsigned char right = 0;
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
        const bool left_edge = from <= interior_start;
        const bool right_edge = to >= interior_end;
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
    static const unsigned char blank[] = "\\blankline" LITRYN_EDIT_NAME_END;
    litryn_authored_plan_edit edit = {.start = from,
                                      .delete_length = to - from,
                                      .insert = whole ? blank : NULL,
                                      .insert_length = whole ? sizeof(blank) - 1 : 0};
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE && whole)
    {
        status = litryn_edit_end_planned_atom(r->source, r->expected_revision, r->expected_length,
                                              &edit, 1, 0, &work);
    }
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
    status = litryn_edit_range_anchored_inline(r, r->target, &object, &work);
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
    size_t capacity = 0;
    size_t used = 0;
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
    size_t start = at; /* One byte earlier where the edit takes in a dot after a name. */
    if (status == LITRYN_OK)
    {
        (void)litryn_edit_encode_literal(encoded, &used, typed, r->replacement_length, !after,
                                         after, pipe);
        work.replacement_bytes_inspected = r->replacement_length;
        /* Text that would continue the construct's name after it (`\\page-number` and `X`)
         * follows an empty option list, `()`, which ends the name (LANGUAGE §12 "Tokens"). */
        bool terminate = false;
        bool dot = false;
        litryn_authored_plan_edit edit = {
            .start = at, .delete_length = 0, .insert = encoded, .insert_length = used};
        size_t typed_end = used;
        status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                               &edit, 1, 0, encoded, 0, &typed_end, NULL, &work);
        used = edit.insert_length;
        status = status == LITRYN_OK
                     ? litryn_edit_command_join(r->source, r->syntax, &edit, 1, 0, &terminate, &dot,
                                                &work, &capability)
                     : status;
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && terminate)
        {
            /* The name end, and the dot it goes before, which the edit then takes in. */
            unsigned char *grown = NULL;
            const size_t end = sizeof(LITRYN_EDIT_NAME_END) - 1 + dot;
            status = litryn_edit_allocate_counted(allocator, used + end, 1, (void **)&grown, &work);
            if (status == LITRYN_OK)
            {
                memcpy(grown, LITRYN_EDIT_NAME_END ".", end);
                memcpy(grown + end, encoded, used);
                if (encoded != local)
                {
                    litryn_deallocate(allocator, encoded, capacity, 1);
                }
                encoded = grown;
                capacity = used += end;
                edit.insert = encoded;
                edit.insert_length = used;
                edit.start -= dot;
                edit.delete_length = dot;
                start = edit.start;
            }
        }
        /* Nothing the typed text spells may join the source beside it: a body or literal
         * opener after the construct, or a comment opened at a line's start. The name's end was
         * checked above. */
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && !terminate)
        {
            status =
                litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability);
        }
        else if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            bool shield = false;
            status = litryn_edit_comment_join(r->source, r->syntax, &edit, 1, 0, &shield, NULL,
                                              &work, &capability);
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
            start, at, encoded, used, used, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, work, out_plan,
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
    status = litryn_edit_range_anchored_inline(r, r->target, &object, work);
    if (status == LITRYN_OK && !object)
    {
        /* Displayed maths, one object of the lines it stands on. */
        litryn_authored_node_info info;
        litryn_authored_construct_info construct = {0};
        status = litryn_authored_result_node(r->result, r->target, &info);
        if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            status = litryn_authored_result_construct(r->result, r->target, &construct);
        }
        work->authored_records_inspected += 2;
        object = status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                 construct.complete && construct.core_form == LITRYN_AUTHORED_CORE_EQUATION;
    }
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
        if (status == LITRYN_OK && litryn_authored_handle_equal(child, r->target))
        {
            /* Written apart, as its own paragraph (displayed maths, an object above its lines). */
            paragraph = origin;
            edge = true;
            break;
        }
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
    litryn_authored_handle owner = scope.content;
    litryn_authored_handle body = litryn_authored_handle_null();
    litryn_authored_core_form container = LITRYN_AUTHORED_CORE_NONE;
    size_t at_index = 0;
    size_t index = 0;
    for (size_t depth = 0; status == LITRYN_OK && depth < 256; ++depth)
    {
        litryn_authored_handle child;
        status = litryn_edit_range_flow_child(r->result, owner, a.start, &child, &index, &work);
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
    size_t start;
    size_t end;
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
            status =
                litryn_edit_range_flow_child(r->result, body, a.start, &child, &at_index, &work);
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
            status = litryn_edit_range_format_child(r->result, body, k, &child, &whole, &work);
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
            status = litryn_edit_range_format_child(r->result, body, k, &child, &whole, &work);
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
    const size_t from = r->selection.start;
    const size_t to = from + r->selection.length;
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
    else if (container != LITRYN_AUTHORED_CORE_CELL)
    {
        /* A heading, an item or a caption emptied stays one (LANGUAGE "Empty blocks"), as Word
         * keeps its style and bullet; its caret line takes the caret. */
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
    else
    {
        status = litryn_edit_range_flow_plain_plan(
            allocator, r, start, end, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan,
            out_disposition, out_capability, out_measurement);
    }
    /* The emptied cell's caret is its empty body's, a gap: the post-edit caret relocates there. */
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
}

/* The bytes between the braces of call `node`'s body, in `step`'s interior; *ok false for none
 * written so. */
static litryn_result call_interior(const litryn_authored_text_edit_request *r,
                                   litryn_authored_content_scope scope, litryn_authored_handle node,
                                   break_step *step, bool *ok,
                                   litryn_authored_edit_measurement *work)
{
    *ok = false;
    const size_t start = step->whole.start;
    const size_t end = start + step->whole.length;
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

/* A wrapper's or container's body between its braces: a call's Content argument, or a fixed
 * scope's canonical `\\strong{`, `\\emph{`, `\\strike{` or `\\underline{`, whose closing brace
 * ends it. */
litryn_result litryn_edit_range_break_interior(const litryn_authored_text_edit_request *r,
                                               litryn_authored_content_scope scope,
                                               litryn_authored_handle node, break_step *step,
                                               bool *ok, litryn_authored_edit_measurement *work)
{
    *ok = false;
    const size_t start = step->whole.start;
    const size_t end = start + step->whole.length;
    if (step->core == LITRYN_AUTHORED_CORE_NONE)
    {
        static const char *const fixed[] = {"\\strong{", "\\emph{", "\\strike{", "\\underline{"};
        const size_t which = step->kind == LITRYN_AUTHORED_STRONG      ? 0
                             : step->kind == LITRYN_AUTHORED_EMPHASIS  ? 1
                             : step->kind == LITRYN_AUTHORED_UNDERLINE ? 3
                                                                       : 2;
        const size_t n = strlen(fixed[which]);
        unsigned char head[16];
        unsigned char last;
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
    return call_interior(r, scope, node, step, ok, work);
}

litryn_result litryn_authored_call_extent(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle call, size_t whole[2],
                                          size_t body[2], bool *out_own)
{
    if (!r || !r->source || !r->syntax || !r->result || !whole || !body || !out_own)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_own = false;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_construct_info construct;
    break_step step = {0};
    litryn_result status = litryn_authored_result_construct(r->result, call, &construct);
    status = status == LITRYN_OK ? litryn_edit_node_whole(r->result, call, &step.whole) : status;
    if (status != LITRYN_OK || !construct.complete || step.whole.source_entry)
    {
        return status;
    }
    bool own = false;
    status =
        call_interior(r, (litryn_authored_content_scope){.records = SIZE_MAX, .bytes = SIZE_MAX},
                      call, &step, &own, &work);
    if (status == LITRYN_OK && own)
    {
        whole[0] = step.whole.start;
        whole[1] = step.whole.start + step.whole.length;
        body[0] = step.interior_start;
        body[1] = step.interior_end;
        *out_own = true;
    }
    return status;
}

/* From `at`, `step` 1 forward or -1 back: past the spaces and line endings there, *apart when a
 * blank line is among them or a body's brace ends them, *brace when one does. */
static litryn_result flow_apart(const litryn_authored_text_edit_request *r, size_t at, int step,
                                bool *apart, bool *brace, litryn_authored_edit_measurement *work)
{
    size_t lf = 0, cr = 0;
    unsigned char byte = ' ';
    litryn_result status = LITRYN_OK;
    while (status == LITRYN_OK && flow_space(byte) && (step > 0 ? at < r->expected_length : at))
    {
        status = flow_byte(r, step > 0 ? at : at - 1, &byte, work);
        lf += byte == '\n';
        cr += byte == '\r';
        at = step > 0 ? at + 1 : at - 1;
    }
    *brace =
        status == LITRYN_OK && (step > 0 ? byte == '}' || byte == ']' : byte == '{' || byte == '[');
    *apart = *brace || lf > 1 || cr > 1;
    return status;
}

litryn_result litryn_authored_call_unwrap(const litryn_authored_text_edit_request *r,
                                          litryn_authored_handle call, litryn_source_edit edits[2],
                                          size_t *out_count, bool *out_alone)
{
    if (!edits || !out_count || !out_alone)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out_count = 0;
    *out_alone = false;
    size_t whole[2], body[2];
    bool own = false, apart[2] = {false, false}, brace[2] = {false, false};
    litryn_authored_edit_measurement work = {0};
    litryn_result status = litryn_authored_call_extent(r, call, whole, body, &own);
    size_t before = whole[0];
    litryn_authored_handle content = litryn_authored_handle_null();
    status =
        status == LITRYN_OK ? litryn_authored_result_root_content(r->result, &content) : status;
    if (status == LITRYN_OK && own)
    {
        status = litryn_edit_range_innermost(r->result, content, whole[0], &content, &work);
        status = status == LITRYN_OK
                     ? litryn_authored_free_before(r, content, whole[0], true, &before, &work)
                     : status;
    }
    for (unsigned side = 0; status == LITRYN_OK && own && side < 2; ++side)
    {
        status = flow_apart(r, side ? whole[1] : before, side ? 1 : -1, &apart[side], &brace[side],
                            &work);
    }
    if (status != LITRYN_OK || !apart[0] || !apart[1])
    {
        return status;
    }
    *out_alone = brace[0] && brace[1];
    unsigned char byte = ' ';
    while (status == LITRYN_OK && body[0] < body[1] && flow_space(byte))
    {
        status = flow_byte(r, body[0], &byte, &work);
        body[0] += status == LITRYN_OK && flow_space(byte);
    }
    byte = ' ';
    while (status == LITRYN_OK && body[0] < body[1] && flow_space(byte))
    {
        status = flow_byte(r, body[1] - 1, &byte, &work);
        body[1] -= status == LITRYN_OK && flow_space(byte);
    }
    const bool blank = body[0] == body[1];
    edits[0] = (litryn_source_edit){.start = whole[0],
                                    .delete_length = (blank ? whole[1] : body[0]) - whole[0]};
    edits[1] = (litryn_source_edit){.start = body[1], .delete_length = whole[1] - body[1]};
    *out_count = status != LITRYN_OK ? 0 : blank ? 1 : 2;
    return status;
}

/* Whether [from, to) holds no line break and no more than BREAK_HEADER bytes: a header or a
 * closing copied to reopen or close a scope is written on one line. */
litryn_result litryn_edit_range_break_header(const litryn_authored_text_edit_request *r,
                                             size_t from, size_t to, bool *ok,
                                             litryn_authored_edit_measurement *work)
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

litryn_result litryn_edit_range_own_lines(const litryn_authored_text_edit_request *r,
                                          const break_step *box, size_t *text, size_t *closer,
                                          litryn_authored_edit_measurement *work)
{
    *text = box->interior_start;
    *closer = box->interior_end;
    bool line = false;
    unsigned char byte = ' ';
    litryn_result status = LITRYN_OK;
    size_t at = box->interior_start;
    while (status == LITRYN_OK && at < box->interior_end && flow_space(byte))
    {
        status = flow_byte(r, at, &byte, work);
        line = line || byte == '\n' || byte == '\r';
        at += status == LITRYN_OK && flow_space(byte);
    }
    *text = line ? at : *text;
    byte = ' ';
    at = box->interior_end;
    for (bool ended = false; status == LITRYN_OK && at > *text && !ended && flow_space(byte);)
    {
        status = flow_byte(r, at - 1, &byte, work);
        ended = byte == '\n' || byte == '\r';
        at -= status == LITRYN_OK && flow_space(byte);
        *closer = ended ? at : *closer;
    }
    if (status == LITRYN_OK && byte == '\n' && *closer < box->interior_end && *closer > *text)
    {
        status = flow_byte(r, *closer - 1, &byte, work);
        *closer -= byte == '\r';
    }
    return status;
}

/* What a list that closes before one of its items and opens again after it is copied from: its
 * header to `*opening`, past the spaces before its first item, and its closing from `*closing`,
 * where those after its last item start, so that both parts are written as the whole was. Spaces
 * longer than BREAK_HEADER are left out. */
litryn_result litryn_edit_range_list_split(const litryn_authored_text_edit_request *r,
                                           const break_step *list, size_t *opening, size_t *closing,
                                           litryn_authored_edit_measurement *work)
{
    size_t first = list->interior_start;
    size_t last = list->interior_end;
    litryn_result status = LITRYN_OK;
    unsigned char byte = ' ';
    while (status == LITRYN_OK && first < last && flow_space(byte))
    {
        status = flow_byte(r, first, &byte, work);
        first += status == LITRYN_OK && flow_space(byte);
    }
    byte = ' ';
    while (status == LITRYN_OK && last > first && flow_space(byte))
    {
        status = flow_byte(r, last - 1, &byte, work);
        last -= status == LITRYN_OK && flow_space(byte);
    }
    *opening = first - list->interior_start <= BREAK_HEADER ? first : list->interior_start;
    *closing = list->interior_end - last <= BREAK_HEADER ? last : list->interior_end;
    return status;
}

/* The spaces and tabs before `at` back to its line's start, or none when other bytes precede it
 * on its line. */
litryn_result litryn_edit_range_break_indent(const litryn_authored_text_edit_request *r, size_t at,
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
litryn_result litryn_edit_range_heading_separation(const litryn_authored_text_edit_request *r,
                                                   size_t start, size_t end, size_t *before,
                                                   size_t *after,
                                                   litryn_authored_edit_measurement *work)
{
    *before = *after = 0;
    size_t lf = 0;
    size_t cr = 0;
    size_t at = end;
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
        /* Reserve the separator, five-byte key, ": " and final "){". */
        if (used > BREAK_HEADER - 11 || values[k].length > BREAK_HEADER - 11 - used)
        {
            return LITRYN_OK;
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

litryn_result litryn_edit_range_break_walk(const litryn_authored_text_edit_request *r,
                                           litryn_authored_content_scope scope, size_t at, bool gap,
                                           bool single, break_walk_path *w,
                                           litryn_authored_edit_measurement *work)
{
    break_step *const path = w->path;
    litryn_authored_handle *const handles = w->handles;
    size_t depth = 0;
    size_t container = SIZE_MAX;
    size_t list = SIZE_MAX;
    w->found = false;
    litryn_authored_handle owner = scope.content;
    litryn_result status = LITRYN_OK;
    const bool marked = r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE;
    if (gap || marked)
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
        status = litryn_edit_range_flow_child(r->result, owner, at, &child, &index, work);
        if (steps == (size_t)4 * BREAK_DEPTH)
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
            if (gap || (info.kind != LITRYN_AUTHORED_TEXT && !marked))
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
            else if ((gap || marked) && list == SIZE_MAX && container == SIZE_MAX)
            {
                /* Above the list, from the root: into the body holding the place. */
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
            status = litryn_edit_range_break_interior(r, scope, child, &path[depth - 1], &ok, work);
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
litryn_result litryn_edit_range_join_body(const litryn_authored_result *result,
                                          litryn_authored_handle call, litryn_authored_handle *out,
                                          litryn_authored_edit_measurement *work)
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

/* Whether [from, to) of the text under `node` shows anything: a letter or mark, a tab or a space
 * of a kind, an object, a field or a note's mark. Whitespace, a `\space` of no kind and a line
 * break show nothing at a paragraph's edge, where they are not set, so a heading or an item holding
 * only them has no text (EDITING "Enter in a heading or a list item"). Past BREAK_DEPTH the text
 * counts as shown, which keeps it. */
static litryn_result flow_shows(const litryn_authored_text_edit_request *r,
                                litryn_authored_handle node, size_t from, size_t to, size_t depth,
                                bool *out, litryn_authored_edit_measurement *work)
{
    *out = false;
    if (from >= to)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(r->result, node, &info);
    ++work->authored_records_inspected;
    for (size_t i = 0; status == LITRYN_OK && !*out && i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info kind;
        litryn_authored_origin whole;
        status = litryn_authored_result_child(r->result, node, i, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &kind);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_node_whole(r->result, child, &whole);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK || whole.source_entry || whole.start >= to ||
            whole.start + whole.length <= from)
        {
            *out = status == LITRYN_OK && whole.source_entry;
            continue;
        }
        if (kind.kind == LITRYN_AUTHORED_TEXT)
        {
            size_t count = 0;
            status = litryn_authored_result_text_fragment_count(r->result, child, &count);
            for (size_t f = 0; status == LITRYN_OK && !*out && f < count; ++f)
            {
                litryn_authored_text_fragment fragment;
                status = litryn_authored_result_text_fragment(r->result, child, f, &fragment);
                ++work->authored_records_inspected;
                if (status != LITRYN_OK)
                {
                    return status;
                }
                const size_t start = fragment.origin.start;
                const size_t end = start + fragment.origin.length;
                if (start >= to || end <= from)
                {
                    continue;
                }
                if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
                {
                    for (size_t at = start > from ? start : from;
                         status == LITRYN_OK && !*out && at < (end < to ? end : to); ++at)
                    {
                        unsigned char byte;
                        status = flow_byte(r, at, &byte, work);
                        *out = status == LITRYN_OK && !flow_space(byte);
                    }
                }
                else
                {
                    *out = fragment.kind != LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE &&
                           fragment.kind != LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE &&
                           fragment.kind != LITRYN_AUTHORED_TEXT_HARD_BREAK &&
                           !(fragment.kind == LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE &&
                             fragment.value == ' ');
                }
            }
        }
        else if (kind.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
        {
            continue;
        }
        else if (depth + 1 >= BREAK_DEPTH)
        {
            *out = true;
            return LITRYN_OK;
        }
        else if (kind.kind == LITRYN_AUTHORED_PARAGRAPH || kind.kind == LITRYN_AUTHORED_CONTENT ||
                 kind.kind == LITRYN_AUTHORED_STRONG || kind.kind == LITRYN_AUTHORED_EMPHASIS ||
                 kind.kind == LITRYN_AUTHORED_STRIKE || kind.kind == LITRYN_AUTHORED_UNDERLINE)
        {
            status = flow_shows(r, child, from, to, depth + 1, out, work);
        }
        else if (kind.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(r->result, child, &construct);
            ++work->authored_records_inspected;
            litryn_authored_handle body = litryn_authored_handle_null();
            if (status == LITRYN_OK && (construct.core_form == LITRYN_AUTHORED_CORE_STYLE ||
                                        construct.core_form == LITRYN_AUTHORED_CORE_LINK))
            {
                status = litryn_edit_range_join_body(r->result, child, &body, work);
            }
            if (status == LITRYN_OK && litryn_authored_handle_is_valid(body))
            {
                status = flow_shows(r, body, from, to, depth + 1, out, work);
            }
            else
            {
                *out = status == LITRYN_OK && construct.core_form != LITRYN_AUTHORED_CORE_BLANKLINE;
            }
        }
        else
        {
            *out = true;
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
        status = litryn_edit_range_flow_child(r->result, flow, at, &child, &index, work);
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
            status = litryn_edit_range_join_body(r->result, child, &body, work);
        }
        else if (info.kind != LITRYN_AUTHORED_STRONG && info.kind != LITRYN_AUTHORED_EMPHASIS &&
                 info.kind != LITRYN_AUTHORED_STRIKE && info.kind != LITRYN_AUTHORED_UNDERLINE)
        {
            return status;
        }
        bool ok = false;
        if (status == LITRYN_OK && !step.whole.source_entry && step.whole.start == at)
        {
            status = litryn_edit_range_break_interior(r, scope, child, &step, &ok, work);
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
    size_t from = r->selection.start;
    size_t to = from + r->selection.length;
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
    status = litryn_edit_range_break_walk(r, scope, gap ? from : a.start, gap, false, &walk, &work);
    if (status != LITRYN_OK || !walk.found ||
        (spans && !litryn_authored_handle_equal(walk.owner, anchored)))
    {
        return status;
    }
    break_step *const path = walk.path;
    const litryn_authored_handle *const handles = walk.handles;
    const size_t depth = walk.depth;
    const size_t container = walk.container;
    const size_t list = walk.list;
    const bool marker = walk.marker;
    if (container == SIZE_MAX || (path[container].core != LITRYN_AUTHORED_CORE_HEADING &&
                                  (list == SIZE_MAX || list > container)))
    {
        return LITRYN_OK;
    }
    /* Below the container: its paragraph and the fixed scopes and spans the text is in, each
     * closed before the break and reopened after it with its own bytes. */
    size_t wrappers[BREAK_DEPTH];
    size_t count = 0;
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
                status =
                    litryn_edit_range_break_interior(r, scope, handles[i], &path[i], &ok, &work);
            }
            bool one_line = false;
            if (status == LITRYN_OK && ok)
            {
                status = litryn_edit_range_break_header(r, path[i].whole.start,
                                                        path[i].interior_start, &one_line, &work);
            }
            if (status == LITRYN_OK && ok && one_line)
            {
                status = litryn_edit_range_break_header(r, path[i].interior_end,
                                                        path[i].whole.start + path[i].whole.length,
                                                        &one_line, &work);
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
        status = litryn_edit_range_flow_cut(r, r->target, from, &cut, &work);
        if (status == LITRYN_OK && cut && to != from)
        {
            status = litryn_edit_range_flow_cut(r, r->target, to, &cut, &work);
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
    /* What stays on each side of the cut: none when it shows nothing (flow_shows), as when only
     * spaces and the wrappers' own braces lie between it and the container's braces. A container
     * whose text shows nothing on either side keeps the bytes' rule. */
    bool before = false, after = false;
    litryn_authored_handle box_body = litryn_authored_handle_null();
    if (!marker)
    {
        status = litryn_edit_range_join_body(r->result, handles[container], &box_body, &work);
    }
    if (status == LITRYN_OK && !marker && litryn_authored_handle_is_valid(box_body))
    {
        status = flow_shows(r, box_body, box->interior_start, from, 0, &before, &work);
        if (status == LITRYN_OK)
        {
            status = flow_shows(r, box_body, to, box->interior_end, 0, &after, &work);
        }
    }
    if (status == LITRYN_OK && !marker && !before && !after)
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
    /* Enter over all of a heading's or an item's text: neither side of the break holds any. */
    if (!marker && !before && !after)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const size_t box_end = box->whole.start + box->whole.length;
    /* The line endings a paragraph written before or after the heading needs. */
    size_t lead_lines = 0;
    size_t trail_lines = 0;
    if (heading)
    {
        /* Objects standing free before it take no room: a paragraph written after them is as far
         * from what is written before them as they are. */
        litryn_authored_handle content = litryn_authored_handle_null();
        size_t first = box->whole.start;
        status = litryn_authored_result_root_content(r->result, &content);
        status = status == LITRYN_OK
                     ? litryn_edit_range_innermost(r->result, content, first, &content, &work)
                     : status;
        status = status == LITRYN_OK
                     ? litryn_authored_free_before(r, content, first, false, &first, &work)
                     : status;
        status = status == LITRYN_OK ? litryn_edit_range_heading_separation(
                                           r, first, box_end, &lead_lines, &trail_lines, &work)
                                     : status;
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
    status = litryn_edit_range_break_indent(r, line_from, &indent_start, &work);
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
        status = litryn_edit_range_break_header(r, box->whole.start, box->interior_start, &one_line,
                                                &work);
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
    static const unsigned char blank[] = "\\blankline" LITRYN_EDIT_NAME_END;
    const size_t blank_length = sizeof(blank) - 1;
    size_t blank_at = SIZE_MAX; /* The one marker written, in the payload. */
    /* An empty item (its body empty, its caret line a gap) ends its list there: it becomes an empty
     * ordinary paragraph after the list, the items after it a list of their own. */
    bool last_item = false, first_item = false;
    size_t next_start = box_end;
    size_t opening = 0, closing_start = 0; /* The list's copied header and closing. */
    /* An empty heading stands whole before the paragraph that follows it. */
    const bool ends_list = marker && !heading;
    before = before || (marker && heading);
    if (ends_list)
    {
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
            status = litryn_edit_range_break_header(r, outer->whole.start, outer->interior_start,
                                                    &header, &work);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_break_header(
                r, outer->interior_end, outer->whole.start + outer->whole.length, &closing, &work);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_list_split(r, outer, &opening, &closing_start, &work);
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
    /* An item written on lines of its own is split into two written so, and one keeping only
     * objects standing free keeps a line for its text. */
    size_t own_start = box->interior_start;
    size_t own_end = box->interior_end;
    bool line = false;
    if (!heading && !marker && before && after)
    {
        size_t first = box->interior_start;
        status = litryn_edit_range_own_lines(r, box, &own_start, &own_end, &work);
        status = status == LITRYN_OK && litryn_authored_handle_is_valid(box_body)
                     ? litryn_authored_free_run(r, box_body, from, &first, &work)
                     : status;
        line = first > box->interior_start;
        status = status == LITRYN_OK && line ? flow_blank(r, first, from, &line, &work) : status;
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    /* One payload, the edits pointing into it. */
    size_t capacity = 6 * separator_length + (size_t)3 * BREAK_HEADER + 2 * blank_length + 16 +
                      (line_from - indent_start) * 2;
    for (size_t w = 0; w < count; ++w)
    {
        const break_step *s = &path[wrappers[w]];
        capacity += (s->interior_start - s->whole.start) +
                    (s->whole.start + s->whole.length - s->interior_end);
    }
    capacity += (box_end - own_end) + (own_start - box->whole.start);
    if (outer)
    {
        capacity += outer->interior_start - outer->whole.start +
                    (outer->whole.start + outer->whole.length - outer->interior_end) +
                    (size_t)2 * BREAK_HEADER + (box->whole.start - gap_start);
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
#define BREAK_BLANK() \
    do \
    { \
        blank_at = used; \
        BREAK_PUT(blank, blank_length); \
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
    size_t edit_count = 0;
    size_t post = 0;
    bool post_blank = false, post_gap = false, edge = false;
    if (ends_list)
    {
        const size_t list_end = outer->whole.start + outer->whole.length;
        if (first_item && last_item)
        {
            /* The list's only item: the list becomes the empty paragraph. */
            BREAK_BLANK();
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
            BREAK_BLANK();
            edits[edit_count++] = (litryn_authored_plan_edit){list_end, 0, payload, used};
        }
        else if (first_item)
        {
            /* The first item goes, with the spaces after it; the paragraph precedes the list. */
            BREAK_BLANK();
            BREAK_SEPARATOR();
            edits[edit_count++] = (litryn_authored_plan_edit){outer->whole.start, 0, payload, used};
            edits[edit_count++] = (litryn_authored_plan_edit){
                box->whole.start, next_start - box->whole.start, NULL, 0};
            post = outer->whole.start;
        }
        else
        {
            /* Between items: the list closes before it and opens again after it. */
            BREAK_COPY(closing_start, list_end - closing_start);
            BREAK_SEPARATOR();
            post = gap_start + used;
            BREAK_BLANK();
            BREAK_SEPARATOR();
            BREAK_COPY(outer->whole.start, opening - outer->whole.start);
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
            BREAK_BLANK();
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
            BREAK_BLANK();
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
        if (line)
        {
            BREAK_BLANK();
        }
        for (size_t w = count; w-- > 0;)
        {
            const break_step *s = &path[wrappers[w]];
            BREAK_COPY(s->interior_end, s->whole.start + s->whole.length - s->interior_end);
        }
        if (heading)
        {
            BREAK_COPY(box->interior_end, box_end - box->interior_end);
            BREAK_SEPARATOR();
            BREAK_PUT(rest_header, rest_header_length);
        }
        else
        {
            BREAK_COPY(own_end, box_end - own_end);
            BREAK_GAP();
            BREAK_COPY(box->whole.start, own_start - box->whole.start);
        }
        for (size_t w = 0; w < count; ++w)
        {
            const break_step *s = &path[wrappers[w]];
            BREAK_COPY(s->whole.start, s->interior_start - s->whole.start);
        }
        size_t spaces = to;
        size_t lines = 0;
        size_t returns = 0;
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
#undef BREAK_BLANK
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
    /* The marker ends its name where what follows it would continue it, the caret moving back
     * with the bytes after it. */
    for (size_t k = 0, shift = 0; status == LITRYN_OK && blank_at != SIZE_MAX && k < edit_count;
         shift += edits[k].insert_length - edits[k].delete_length, ++k)
    {
        if (edits[k].insert != payload)
        {
            continue;
        }
        const size_t written = edits[k].insert_length;
        const size_t marker_at = edits[k].start + shift + blank_at;
        size_t marker_end = blank_at + blank_length;
        status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                               edits, edit_count, k, payload, blank_at, &marker_end,
                                               NULL, &work);
        post -= post > marker_at ? written - edits[k].insert_length : 0;
        break;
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
    const size_t from = r->selection.start;
    const size_t to = from + r->selection.length;
    if (status != LITRYN_OK || a.source_entry || from < a.start || to > a.start + a.length)
    {
        return status;
    }
    /* The path down to the Text: through a figure or a table, then its caption. */
    break_step figure = {.core = LITRYN_AUTHORED_CORE_NONE};
    break_step caption = figure;
    litryn_authored_handle owner = scope.content;
    litryn_authored_handle caption_body = litryn_authored_handle_null();
    /* An empty caption's caret line is its empty Content, a gap: the path is the file's. */
    const bool gap = r->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    if (gap)
    {
        status = litryn_authored_result_root_content(r->result, &owner);
        ++work.authored_records_inspected;
    }
    for (size_t steps = 0; status == LITRYN_OK; ++steps)
    {
        if (gap && litryn_authored_handle_equal(owner, r->target))
        {
            break;
        }
        litryn_authored_handle child;
        size_t index = 0;
        status = litryn_edit_range_flow_child(r->result, owner, gap ? from : a.start, &child,
                                              &index, &work);
        if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child) ||
            steps == (size_t)4 * BREAK_DEPTH)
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
        else if ((step.core == LITRYN_AUTHORED_CORE_FIGURE ||
                  step.core == LITRYN_AUTHORED_CORE_TABLE) &&
                 caption.core == LITRYN_AUTHORED_CORE_NONE)
        {
            figure = step;
        }
        else if (step.core != LITRYN_AUTHORED_CORE_BLOCK &&
                 step.core != LITRYN_AUTHORED_CORE_STYLE &&
                 (!gap || figure.core != LITRYN_AUTHORED_CORE_NONE))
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
        if (step.core == LITRYN_AUTHORED_CORE_CAPTION)
        {
            caption_body = content;
        }
        if (step.core == LITRYN_AUTHORED_CORE_CAPTION || step.core == LITRYN_AUTHORED_CORE_FIGURE ||
            step.core == LITRYN_AUTHORED_CORE_TABLE)
        {
            bool ok = false;
            status = litryn_edit_range_break_interior(
                r, scope, child, step.core == LITRYN_AUTHORED_CORE_CAPTION ? &caption : &figure,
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
    /* Nothing shown between the caret and the caption's end, and only spaces and closings to the
     * figure's end: the caption's text's end. */
    const size_t figure_end = figure.whole.start + figure.whole.length;
    const size_t caption_end = caption.whole.start + caption.whole.length;
    bool at_end = from == to;
    if (at_end)
    {
        bool shown = false;
        status = flow_shows(r, caption_body, to, caption.interior_end, 0, &shown, &work);
        at_end = !shown;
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
    size_t lines = 0;
    size_t at = figure_end;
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
    static const unsigned char blank[] = "\\blankline" LITRYN_EDIT_NAME_END;
    unsigned char payload[(size_t)4 * 2 + sizeof(blank)];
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
    litryn_authored_plan_edit edit = {figure_end, 0, payload, used};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t written = used;
    status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                           &edit, 1, 0, payload, 0, &written, NULL, &work);
    status = status == LITRYN_OK
                 ? litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability)
                 : status;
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
    if (r->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        return litryn_edit_range_empty_item(allocator, r, scope, ending, out_applies, out_plan,
                                            out_disposition, out_capability, out_measurement);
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
