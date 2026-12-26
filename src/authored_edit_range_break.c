/* An anchored object deleted or typed beside, a container deleted, and the walk down to the call
 * an edit stands in. */
#include "authored_edit.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include <string.h>

litryn_result litryn_authored_anchored_delete_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *r,
    litryn_authored_content_scope scope, bool *out_applies,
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
    size_t from = r->selection.start;
    size_t to = from + r->selection.length;
    /* Down from the scope through its Paragraph, \block and \format bodies and native scopes to
     * the Content whose children hold the range's ends apart, or the one object it is. */
    litryn_authored_handle owner = scope.content;
    litryn_authored_handle ci;
    litryn_authored_handle cj;
    size_t i = 0;
    size_t j = 0;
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
        if (status != LITRYN_OK)
        {
            return status;
        }
        if ((right >= 0x80 && from > interior_start && !flow_space(left)) ||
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
    /* The paragraph of the scope's Content holding the construct as its first or last child, or the
     * construct itself, written apart as its own (displayed maths, an object above its lines). */
    litryn_authored_handle child;
    litryn_authored_origin paragraph = {0};
    size_t index = 0;
    status =
        litryn_edit_range_flow_child(r->result, scope.content, whole.start, &child, &index, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(child))
    {
        return status;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(r->result, child, &info);
    status = status == LITRYN_OK ? litryn_edit_node_whole(r->result, child, &paragraph) : status;
    work->authored_records_inspected += 2;
    bool edge = litryn_authored_handle_equal(child, r->target);
    if (status == LITRYN_OK && !edge && info.kind == LITRYN_AUTHORED_PARAGRAPH &&
        info.child_count && whole.start + whole.length <= paragraph.start + paragraph.length)
    {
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
            allocator, r, start, end, start, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan,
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
    if (status != LITRYN_OK || !own)
    {
        return status; /* A call of another file, or without a body, has no extent here. */
    }
    size_t before = whole[0];
    litryn_authored_handle content = litryn_authored_handle_null();
    status = litryn_authored_result_root_content(r->result, &content);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_innermost(r->result, content, whole[0], &content, &work);
        status = status == LITRYN_OK
                     ? litryn_authored_free_before(r, content, whole[0], true, &before, &work)
                     : status;
    }
    for (unsigned side = 0; status == LITRYN_OK && side < 2; ++side)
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
 * a paragraph"), but a paragraph written beside it is ordinary text, which would otherwise run on
 * into that text. */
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

litryn_result litryn_edit_range_break_walk(const litryn_authored_text_edit_request *r,
                                           litryn_authored_content_scope scope, size_t at, bool gap,
                                           break_walk_path *w,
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
