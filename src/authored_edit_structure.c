#include "authored_edit_structure.h"
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "root_declaration.h"
#include "syntax_internal.h"
#include <string.h>

/* Encode a new positioned Paragraph's literal payload into caller-owned storage. No two raw
 * hyphens touch in it, so none opens a comment whether its place reads text (a `--` starting a
 * line) or code (a `--` anywhere): a run of hyphens is written as `\\--` pairs, after a plain `-`
 * when the run is odd. The pairs mean exactly the hyphens typed. */
static litryn_result encode_positioned(litryn_allocator allocator,
                                       const litryn_authored_text_edit_request *request,
                                       unsigned char **out, size_t *out_length,
                                       size_t *out_capacity,
                                       litryn_authored_edit_measurement *measurement)
{
    const unsigned char *bytes = request->replacement;
    size_t literal = 0;
    size_t length = 0;
    *out = NULL;
    *out_length = *out_capacity = 0;
    bool pipe = false;
    litryn_result found = litryn_edit_pipe(request->syntax, request->selection.start, bytes,
                                           request->replacement_length, &pipe, measurement);
    if (found != LITRYN_OK)
    {
        return found;
    }
    if (!litryn_edit_encode_literal(NULL, &literal, bytes, request->replacement_length, true, true,
                                    pipe))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t capacity;
    if (!litryn_edit_add_size(literal, literal / 2 + 1, &capacity))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    unsigned char *encoded = NULL;
    litryn_result status =
        litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&encoded, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    (void)litryn_edit_encode_literal(encoded, &length, bytes, request->replacement_length, true,
                                     true, pipe);
    /* Rewrite in place from the end, where the spelling only grows. */
    size_t pairs = 0;
    for (size_t i = 0; i < length;)
    {
        size_t run = 0;
        while (i + run < length && encoded[i + run] == '-')
        {
            ++run;
        }
        pairs += run / 2;
        i += run ? run : 1;
    }
    size_t to = length + pairs;
    for (size_t from = length; from != 0;)
    {
        size_t run = 0;
        while (from - run != 0 && encoded[from - run - 1] == '-')
        {
            ++run;
        }
        if (run == 0)
        {
            encoded[--to] = encoded[--from];
            continue;
        }
        from -= run;
        for (size_t k = 0; k < run / 2; ++k)
        {
            to -= 3;
            memcpy(encoded + to, "\\--", 3);
        }
        if (run % 2)
        {
            encoded[--to] = '-';
        }
    }
    *out = encoded;
    *out_length = length + pairs;
    *out_capacity = capacity;
    return LITRYN_OK;
}

litryn_result litryn_edit_plan_empty_body(litryn_allocator allocator,
                                          const litryn_authored_text_edit_request *request,
                                          bool replacement_horizontal,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_node_info info;
    litryn_authored_handle body;
    litryn_authored_origin origin;
    unsigned char *encoded = NULL;
    size_t encoded_length = 0;
    size_t capacity = 0;
    size_t origin_end;
    litryn_result status = litryn_authored_result_node(request->result, request->target, &info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_edit_root_content(request->result, &body, &origin);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.kind != LITRYN_AUTHORED_CONTENT || info.child_count != 0 || info.issue_count != 0 ||
        !litryn_authored_handle_equal(body, request->target))
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET, measurement,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }

    if (!litryn_edit_add_size(origin.start, origin.length, &origin_end))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (request->selection.length != 0 ||
        request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start < origin.start || request->selection.start > origin_end)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, measurement,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }
    if (request->replacement_length == 0 || replacement_horizontal)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_EMPTY_BLOCK, measurement,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }

    if (request->selection.start != 0)
    {
        unsigned char previous;
        status = litryn_source_copy(request->source, request->expected_revision,
                                    request->selection.start - 1, 1, &previous);
        ++measurement.source_bytes_copied;
        ++measurement.context_bytes_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (previous != '\r' && previous != '\n')
        {
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, measurement,
                                           out_plan, out_disposition, out_capability,
                                           out_measurement);
        }
    }
    status =
        encode_positioned(allocator, request, &encoded, &encoded_length, &capacity, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* The validated empty root Content has no Content sibling to capture;
     * only its trivia, ancestor closer or EOF can follow this insertion. */
    measurement.replacement_bytes_inspected = request->replacement_length;
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){.source = request->source,
                                     .source_id = request->source_id,
                                     .expected_revision = request->expected_revision,
                                     .expected_length = request->expected_length},
        request->selection.start, request->selection.start, encoded, encoded_length, encoded_length,
        LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS, measurement, out_plan, out_disposition, out_capability,
        out_measurement);
    litryn_deallocate(allocator, encoded, capacity, 1);
    return status;
}

static litryn_result position_body(const litryn_authored_text_edit_request *request,
                                   litryn_authored_paragraph_gap *gap, size_t *start, size_t *end,
                                   litryn_authored_edit_capability *capability,
                                   litryn_authored_edit_measurement *measurement)
{
    litryn_authored_origin origin;
    litryn_result status =
        litryn_edit_request_body(request, &gap->body, &origin, start, end, capability, measurement);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(request->result, gap->body, &info);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (info.child_count == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    gap->slot_count = info.child_count + 1;
    return LITRYN_OK;
}

/* Count physical line endings next to the insertion, stopping at two or at the
 * nearest non-whitespace byte. The caller has already proved its owning bounds.
 * CRLF remains indivisible and all reads are included in planner measurements. */
static litryn_result position_newlines(const litryn_authored_text_edit_request *request,
                                       size_t position, size_t limit, bool before, size_t *count,
                                       litryn_authored_edit_measurement *measurement)
{
    unsigned char previous = 0;
    *count = 0;
    while (position != limit && *count < 2)
    {
        unsigned char byte;
        litryn_result status =
            litryn_edit_source_byte(request->source, request->expected_revision,
                                    before ? position - 1 : position, &byte, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
        {
            break;
        }
        if ((byte == '\r' || byte == '\n') &&
            !(before ? byte == '\r' && previous == '\n' : byte == '\n' && previous == '\r'))
        {
            ++*count;
        }
        previous = byte;
        position = before ? position - 1 : position + 1;
    }
    return LITRYN_OK;
}

/* A direct-root publication declaration, by its one-segment command name. */
static litryn_result root_declaration(const litryn_authored_text_edit_request *request,
                                      litryn_authored_handle body, litryn_authored_handle child,
                                      bool *declaration,
                                      litryn_authored_edit_measurement *measurement)
{
    litryn_authored_handle root;
    litryn_authored_node_info node;
    *declaration = false;
    litryn_result status;
    status = litryn_authored_result_root_content(request->result, &root);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_node(request->result, child, &node);
    if (status != LITRYN_OK)
    {
        return status;
    }
    ++measurement->authored_records_inspected;
    if (!litryn_authored_handle_equal(root, body) ||
        node.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return LITRYN_OK;
    }
    litryn_authored_name name;
    size_t segments;
    litryn_authored_origin segment;
    status = litryn_authored_result_name(request->result, child, &name);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_authored_result_name_segment_count(request->result, name, &segments);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (segments != 1)
    {
        return LITRYN_OK;
    }
    status = litryn_authored_result_name_segment(request->result, name, 0, &segment);
    if (status != LITRYN_OK)
    {
        return status;
    }
    char spelled[16];
    if (!segment.length || segment.length >= sizeof(spelled))
    {
        return LITRYN_OK;
    }
    status = litryn_authored_result_copy_origin(request->result, &segment, request->source_id,
                                                request->source, spelled);
    if (status != LITRYN_OK)
    {
        return status;
    }
    spelled[segment.length] = 0;
    *declaration = litryn_root_declaration_name(spelled);
    return LITRYN_OK;
}

/* Configuration and root declarations may bound a new paragraph without becoming
 * a deletion/join target. Only these gap/separator queries admit them; source between
 * the exact declaration envelope and the insertion still has to be ordinary whitespace. */
static litryn_result position_gap_child(const litryn_authored_text_edit_request *request,
                                        litryn_authored_handle body, size_t index,
                                        litryn_authored_handle *child,
                                        litryn_authored_origin *origin, bool *boundary,
                                        litryn_authored_edit_capability *capability,
                                        litryn_authored_edit_measurement *measurement)
{
    litryn_result status = litryn_edit_position_child(request, body, index, child, origin, boundary,
                                                      capability, measurement);
    if (status != LITRYN_OK || *capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    litryn_authored_configuration_info configuration;
    status = litryn_authored_result_configuration(
        request->result, litryn_authored_result_root(request->result), &configuration);
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    bool declaration = false;
    status = root_declaration(request, body, *child, &declaration, measurement);
    if (status != LITRYN_OK || declaration)
    {
        *capability = declaration ? LITRYN_AUTHORED_EDIT_CAPABLE : *capability;
        *boundary = declaration;
        return status;
    }
    if (!configuration.structurally_valid)
    {
        return status;
    }
    litryn_authored_reference reference;
    status = litryn_authored_result_reference(
        request->result, litryn_authored_result_root(request->result), 1, &reference);
    ++measurement->authored_records_inspected;
    if (status == LITRYN_OK && reference.kind == LITRYN_AUTHORED_REFERENCE_DOCUMENT_CONFIGURATION &&
        litryn_authored_handle_equal(reference.target, *child))
    {
        *capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        *boundary = true;
    }
    return status;
}

litryn_result litryn_authored_paragraph_gap_query(const litryn_authored_text_edit_request *request,
                                                  bool by_position, size_t key,
                                                  litryn_authored_paragraph_gap *out_gap,
                                                  litryn_authored_edit_capability *out_capability,
                                                  litryn_authored_edit_measurement *out_measurement)
{
    if (request == NULL || out_gap == NULL || out_capability == NULL || out_measurement == NULL)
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
    litryn_authored_paragraph_gap gap = {0};
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t start;
    size_t end;
    status = position_body(request, &gap, &start, &end, &capability, &measurement);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    gap.slot = key;
    if (by_position)
    {
        if (key < start || key > end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status = litryn_edit_position_slot(request, &gap, key, &measurement);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (gap.slot >= gap.slot_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    gap.start = start;
    gap.end = end;
    bool left_marker = false, right_marker = false;
    litryn_authored_origin left = {0};
    litryn_authored_origin right = {0};
    if (gap.slot != 0)
    {
        status = position_gap_child(request, gap.body, gap.slot - 1, &gap.left, &left, &left_marker,
                                    &capability, &measurement);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        gap.start = left.start + left.length;
    }
    if (gap.slot + 1 < gap.slot_count)
    {
        status = position_gap_child(request, gap.body, gap.slot, &gap.right, &right, &right_marker,
                                    &capability, &measurement);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        gap.end = right.start;
    }
    gap.position = gap.end;
    if (gap.start > gap.end || (by_position && key != gap.position))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    bool whitespace, newline;
    status = litryn_edit_whitespace_source_range(request->source, request->expected_revision,
                                                 gap.start, gap.end, gap.start == 0, &whitespace,
                                                 &newline, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!whitespace)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    /* A blank physical line, an adjacent marker, or an actually empty body
     * establishes a vacancy. A bare Text edge is never reclassified as a gap. */
    size_t lines = 0;
    status = position_newlines(request, gap.end, gap.slot == 0 ? start : left.start, true, &lines,
                               &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (gap.slot_count != 1 && !left_marker && !right_marker && lines < 2)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY;
    }
done:
    if (status != LITRYN_OK)
    {
        return status;
    }
    /* Slot count remains available for bounded enumeration even on a miss. */
    *out_gap = gap;
    *out_capability = capability;
    *out_measurement = measurement;
    return LITRYN_OK;
}

litryn_result litryn_authored_content_gap_query(const litryn_authored_text_edit_request *request,
                                                litryn_authored_content_scope scope, size_t slot,
                                                litryn_authored_paragraph_gap *out_gap,
                                                litryn_authored_edit_capability *out_capability,
                                                litryn_authored_edit_measurement *out_measurement)
{
    if (!request || !out_gap || !out_capability || !out_measurement || !scope.records ||
        !scope.bytes || !request->syntax)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (request->expected_length > scope.bytes || request->syntax->records.count > scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_text_edit_request scoped = *request;
    scoped.content_scope = &scope;
    litryn_authored_paragraph_gap gap;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    litryn_result status =
        litryn_authored_paragraph_gap_query(&scoped, false, slot, &gap, &capability, &work);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (work.authored_records_inspected > scope.records ||
        work.syntax_records_inspected > scope.records || work.context_bytes_inspected > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out_gap = gap;
    *out_capability = capability;
    *out_measurement = work;
    return LITRYN_OK;
}

/* Whether child `index` of `body` is a paragraph separator with only whitespace between it and
 * `position` (before it when `before`). */
static litryn_result flow_separator(const litryn_authored_text_edit_request *request,
                                    litryn_authored_handle body, size_t index, size_t position,
                                    bool before, bool *out,
                                    litryn_authored_edit_measurement *measurement)
{
    *out = false;
    litryn_authored_handle child;
    litryn_authored_node_info info;
    litryn_authored_origin origin;
    litryn_result status = litryn_authored_result_child(request->result, body, index, &child);
    if (status == LITRYN_OK)
    {
        status = litryn_authored_result_node(request->result, child, &info);
    }
    ++measurement->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR || info.flags ||
        info.issue_count)
    {
        return status;
    }
    status = litryn_edit_node_whole(request->result, child, &origin);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const size_t from = before ? origin.start + origin.length : position;
    const size_t to = before ? position : origin.start;
    if (origin.source_entry || from > to)
    {
        return LITRYN_OK;
    }
    bool whitespace = false, newline = false;
    status = litryn_edit_whitespace_source_range(request->source, request->expected_revision, from,
                                                 to, false, &whitespace, &newline, measurement);
    *out = status == LITRYN_OK && whitespace;
    return status;
}

/* Produce only the missing separators around one authorized insertion or
 * replacement. Current neighbor handles are checked directly; arbitrary
 * source braces/comments are never treated as paragraph evidence. */
static litryn_result position_separators(const litryn_authored_text_edit_request *request,
                                         size_t start, size_t end, size_t *prefix, size_t *suffix,
                                         litryn_authored_edit_capability *capability,
                                         litryn_authored_edit_measurement *measurement)
{
    *prefix = 0;
    *suffix = 0;
    litryn_authored_paragraph_gap gap = {0};
    size_t body_start;
    size_t body_end;
    litryn_result status =
        position_body(request, &gap, &body_start, &body_end, capability, measurement);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    if (start < body_start || end > body_end || start > end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    status = litryn_edit_position_slot(request, &gap, start, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t left_slot = gap.slot;
    status = litryn_edit_position_slot(request, &gap, end, measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        bool before = side == 0;
        size_t slot = before ? left_slot : gap.slot;
        size_t bound = before ? body_start : body_end;
        bool present = before ? slot != 0 : slot + 1 < gap.slot_count;
        if (present)
        {
            litryn_authored_handle child;
            litryn_authored_origin origin;
            bool marker;
            /* In a transparent flow's body (a \\format's) the paragraph break beside is its own
             * separator node: present, so none is written on that side. */
            bool separator = false;
            status = flow_separator(request, gap.body, before ? slot - 1 : slot,
                                    before ? start : end, before, &separator, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (separator)
            {
                continue;
            }
            status = position_gap_child(request, gap.body, before ? slot - 1 : slot, &child,
                                        &origin, &marker, capability, measurement);
            if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return status;
            }
            if ((before && origin.start + origin.length > start) || (!before && origin.start < end))
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                return LITRYN_OK;
            }
            bound = origin.start;
            bool whitespace, newline;
            status = litryn_edit_whitespace_source_range(
                request->source, request->expected_revision,
                before ? origin.start + origin.length : end, before ? start : origin.start, false,
                &whitespace, &newline, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!whitespace)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                return LITRYN_OK;
            }
            size_t lines;
            status = position_newlines(request, before ? start : end, bound, before, &lines,
                                       measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            size_t required = 2;
            if (marker)
            {
                litryn_authored_construct_info construct;
                status = litryn_authored_result_construct(request->result, child, &construct);
                ++measurement->authored_records_inspected;
                if (status != LITRYN_OK)
                {
                    return status;
                }
                /* A configuration is already a block boundary. One physical
                 * newline separates new prose without extending its header. */
                bool declaration = false;
                status = root_declaration(request, gap.body, child, &declaration, measurement);
                if (status != LITRYN_OK)
                {
                    return status;
                }
                if (construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT || declaration)
                {
                    required = 1;
                }
            }
            const size_t missing = lines < required ? required - lines : 0;
            if (before)
            {
                *prefix = missing;
            }
            else
            {
                *suffix = missing;
            }
        }
        else
        {
            bool whitespace, newline;
            status = litryn_edit_whitespace_source_range(
                request->source, request->expected_revision, before ? bound : end,
                before ? start : bound, before && bound == 0, &whitespace, &newline, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!whitespace)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                return LITRYN_OK;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_edit_position_plan(litryn_allocator allocator,
                                        const litryn_authored_text_edit_request *request,
                                        size_t start, size_t end, const unsigned char *payload,
                                        size_t payload_length, bool following_gap,
                                        litryn_authored_edit_measurement measurement,
                                        litryn_authored_text_edit_plan **out_plan,
                                        litryn_authored_edit_disposition *out_disposition,
                                        litryn_authored_edit_capability *out_capability,
                                        litryn_authored_edit_measurement *out_measurement)
{
    size_t prefix;
    size_t suffix;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status =
        position_separators(request, start, end, &prefix, &suffix, &capability, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    }
    if (suffix != 0)
    {
        litryn_authored_paragraph_gap gap = {0};
        size_t body_start;
        size_t body_end;
        status = position_body(request, &gap, &body_start, &body_end, &capability, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        status = litryn_edit_position_slot(request, &gap, end, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (gap.slot + 1 < gap.slot_count)
        {
            litryn_authored_handle right;
            litryn_authored_origin origin;
            bool marker;
            status = position_gap_child(request, gap.body, gap.slot, &right, &origin, &marker,
                                        &capability, &measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                               out_capability, out_measurement);
            }
        }
    }
    if (following_gap)
    {
        suffix = 2;
    }
    const unsigned char *ending;
    size_t ending_length;
    litryn_edit_single_line_ending_bytes(request->line_ending, &ending, &ending_length);
    /* A retained CR and newly emitted LF (or the converse on the right)
     * form one CRLF, not two physical line endings. Account for that seam. */
    if (prefix != 0 && start != 0 && ending[0] == '\n')
    {
        unsigned char byte;
        status = litryn_edit_source_byte(request->source, request->expected_revision, start - 1,
                                         &byte, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\r')
        {
            ++prefix;
        }
    }
    if (suffix != 0 && end < request->expected_length && ending[ending_length - 1] == '\r')
    {
        unsigned char byte;
        status = litryn_edit_source_byte(request->source, request->expected_revision, end, &byte,
                                         &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == '\n')
        {
            ++suffix;
        }
    }
    size_t padding = (prefix + suffix) * ending_length;
    if (payload_length > SIZE_MAX - padding)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t capacity = payload_length + padding;
    unsigned char *bytes = NULL;
    status = litryn_edit_allocate_counted(allocator, capacity, 1, (void **)&bytes, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    size_t n = 0;
    for (size_t i = 0; i < prefix; ++i)
    {
        memcpy(bytes + n, ending, ending_length);
        n += ending_length;
    }
    if (payload_length != 0)
    {
        memcpy(bytes + n, payload, payload_length);
    }
    n += payload_length;
    size_t caret = n;
    for (size_t i = 0; i < suffix; ++i)
    {
        memcpy(bytes + n, ending, ending_length);
        n += ending_length;
    }
    if (following_gap)
    {
        caret = n;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        start, end, bytes, n, caret,
        following_gap ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        measurement, out_plan, out_disposition, out_capability, out_measurement);
    litryn_deallocate(allocator, bytes, capacity, 1);
    if (status == LITRYN_OK && following_gap && *out_plan != NULL)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
}

/* Enter may adopt an already proved gap without changing source or publication. */
litryn_result litryn_edit_position_after(litryn_allocator allocator,
                                         const litryn_authored_text_edit_request *request,
                                         size_t position,
                                         litryn_authored_edit_measurement measurement,
                                         litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_paragraph_gap gap = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t start;
    size_t end;
    litryn_result status = position_body(request, &gap, &start, &end, &capability, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto refused;
    }
    status = litryn_edit_position_slot(request, &gap, position, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_edit_measurement query;
    status =
        litryn_authored_paragraph_gap_query(request, false, gap.slot, &gap, &capability, &query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    status = litryn_edit_include_edit_measurement(&measurement, query);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE &&
        capability != LITRYN_AUTHORED_EDIT_UNSUPPORTED_CREATION_BOUNDARY)
    {
        goto refused;
    }
    const unsigned char *ending;
    size_t length;
    litryn_edit_line_ending_bytes(request->line_ending, &ending, &length);
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        length = 0;
    }
    else
    {
        size_t lines;
        litryn_authored_origin left;
        status = litryn_edit_node_whole(request->result, gap.left, &left);
        if (status != LITRYN_OK)
        {
            return status;
        }
        status = position_newlines(request, gap.position, left.start, true, &lines, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        length = (2 - lines) * (length / 2);
        if (request->line_ending == LITRYN_AUTHORED_EDIT_LINE_LF && gap.position != 0)
        {
            unsigned char byte;
            status = litryn_edit_source_byte(request->source, request->expected_revision,
                                             gap.position - 1, &byte, &measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (byte == '\r')
            {
                ++length;
            }
        }
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        gap.position, gap.position, ending, length, length, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        measurement, out_plan, out_disposition, out_capability, out_measurement);
    if (status == LITRYN_OK)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
refused:
    return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                   out_capability, out_measurement);
}

litryn_result litryn_edit_position_marker(litryn_allocator allocator,
                                          const litryn_authored_text_edit_request *request,
                                          size_t position, litryn_authored_edit_measurement work,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_work)
{
    static const unsigned char marker[] = "\\blankline{}";
    litryn_result status = litryn_edit_position_plan(allocator, request, position, position, marker,
                                                     sizeof(marker) - 1, false, work, out_plan,
                                                     out_disposition, out_capability, out_work);
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_edit_post_selection *post =
            &litryn_authored_plan_draft_get(*out_plan)->post_selection;
        post->start -= sizeof(marker) - 1;
        post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    return status;
}

litryn_result litryn_edit_plan_blankline(litryn_allocator allocator,
                                         const litryn_authored_text_edit_request *request,
                                         bool enter, litryn_authored_text_edit_plan **out_plan,
                                         litryn_authored_edit_disposition *out_disposition,
                                         litryn_authored_edit_capability *out_capability,
                                         litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_measurement measurement = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_profile_projection *projection = NULL;
    litryn_authored_profile_block block;
    litryn_authored_profile_context context;
    unsigned char *encoded = NULL;
    size_t capacity = 0;
    size_t length = 0;
    litryn_result status = litryn_edit_project_edit_content(
        request->content_scope, allocator, request->source, request->syntax, request->result,
        request->source_id, request->expected_revision, request->expected_length, request->target,
        litryn_authored_handle_null(), &projection, &block, &context, &measurement, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (block.kind != LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE ||
        (!enter && request->replacement_length == 0))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        goto done;
    }
    if (request->selection.length != 0 || request->selection.start != context.whole_origin.start ||
        request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    litryn_authored_handle body;
    litryn_authored_origin body_origin;
    size_t start;
    size_t end;
    size_t entry;
    size_t owner;
    status = litryn_edit_request_body(request, &body, &body_origin, &start, &end, &capability,
                                      &measurement);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_profile_root_syntax_entry(request->syntax, &block, &context, body_origin,
                                                   &entry, &owner, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    const litryn_syntax_record *wrapper = litryn_syntax_record_at(request->syntax, entry);
    /* No authored comments may disappear as part of literal typing. */
    for (size_t i = entry; i < entry + wrapper->as.node.entries; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, i);
        ++measurement.syntax_records_inspected;
        if (!enter && record->type == LITRYN_SYNTAX_RECORD_NODE &&
            record->as.node.kind == LITRYN_SYNTAX_COMMENT)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            goto done;
        }
    }
    if (context.whole_origin.start < start || context.whole_origin.start > end ||
        context.whole_origin.length > end - context.whole_origin.start)
    {
        status = LITRYN_ERROR_INVALID_ARGUMENT;
        goto done;
    }
    const size_t marker_end = context.whole_origin.start + context.whole_origin.length;
    if (enter)
    {
        status =
            request->content_scope
                ? litryn_edit_position_marker(allocator, request, marker_end, measurement, out_plan,
                                              out_disposition, out_capability, out_measurement)
                : litryn_edit_position_after(allocator, request, marker_end, measurement, out_plan,
                                             out_disposition, out_capability, out_measurement);
        goto done;
    }
    status = encode_positioned(allocator, request, &encoded, &length, &capacity, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    measurement.replacement_bytes_inspected = request->replacement_length;
    status = litryn_edit_position_plan(allocator, request, context.whole_origin.start, marker_end,
                                       encoded, length, false, measurement, out_plan,
                                       out_disposition, out_capability, out_measurement);
done:
    litryn_deallocate(allocator, encoded, capacity, 1);
    litryn_authored_profile_projection_destroy(projection);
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

litryn_result litryn_authored_paragraph_position_plan_create(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request, bool enter,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL ||
        (request->replacement == NULL && request->replacement_length != 0) ||
        (request->target_kind != LITRYN_AUTHORED_EDIT_BLANKLINE &&
         request->target_kind != LITRYN_AUTHORED_EDIT_PARAGRAPH_START) ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        request->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR)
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
    bool horizontal;
    litryn_authored_edit_measurement measurement = {0};
    if ((!enter && (request->replacement_length == 0 ||
                    !litryn_edit_replacement_valid(request->replacement,
                                                   request->replacement_length, &horizontal))) ||
        request->selection.length != 0 ||
        request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, measurement,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }
    if (request->target_kind == LITRYN_AUTHORED_EDIT_BLANKLINE)
    {
        return litryn_edit_plan_blankline(allocator, request, enter, out_plan, out_disposition,
                                          out_capability, out_measurement);
    }
    litryn_authored_paragraph_gap gap;
    litryn_authored_edit_capability capability;
    status = litryn_authored_paragraph_gap_query(request, true, request->selection.start, &gap,
                                                 &capability, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    }
    if (enter)
    {
        static const unsigned char marker[] = "\\blankline{}";
        return litryn_edit_position_plan(allocator, request, gap.position, gap.position, marker,
                                         sizeof(marker) - 1, true, measurement, out_plan,
                                         out_disposition, out_capability, out_measurement);
    }
    size_t capacity = 0;
    size_t length = 0;
    unsigned char *encoded = NULL;
    status = encode_positioned(allocator, request, &encoded, &length, &capacity, &measurement);
    if (status != LITRYN_OK)
    {
        return status;
    }
    measurement.replacement_bytes_inspected = request->replacement_length;
    status = litryn_edit_position_plan(allocator, request, gap.position, gap.position, encoded,
                                       length, false, measurement, out_plan, out_disposition,
                                       out_capability, out_measurement);
    litryn_deallocate(allocator, encoded, capacity, 1);
    return status;
}

static litryn_result plan_formatted_deletion(litryn_allocator allocator,
                                             const litryn_authored_paragraph_text_request *request,
                                             bool retained_prefix,
                                             litryn_authored_text_edit_plan **out_plan,
                                             litryn_authored_edit_disposition *out_disposition,
                                             litryn_authored_edit_capability *out_capability,
                                             litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL || request->replacement != NULL ||
        request->replacement_length != 0 || request->selection.length == 0 ||
        request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    bool planned = false;
    litryn_authored_formatted_text context = {0};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status =
        litryn_authored_formatted_text_query(allocator, request, &context, &capability, &work);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_edit_paragraph_context paragraph = {0};
    status = litryn_edit_find_paragraph_context(request->syntax, request->result,
                                                request->paragraph, &paragraph, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (litryn_edit_deletion_has_comment(request, &paragraph, &work))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    size_t start = request->selection.start;
    size_t end;
    if (!litryn_edit_add_size(start, request->selection.length, &end) ||
        start < context.leaf_start || end > context.leaf_end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    if (start != context.leaf_start || end != context.leaf_end)
    {
        litryn_authored_edit_measurement component = {0};
        status = litryn_authored_delete_plan_create(
            allocator, request, LITRYN_AUTHORED_DELETE_SELECTION, false, retained_prefix, out_plan,
            out_disposition, out_capability, &component);
        planned = status == LITRYN_OK;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, component);
        }
        if (status == LITRYN_OK && *out_plan != NULL)
        {
            litryn_authored_plan_draft_get((*out_plan))->measurement = work;
        }
        if (status == LITRYN_OK && out_measurement != NULL)
        {
            *out_measurement = work;
        }
        goto done;
    }
    if (start != context.text.start || end != context.text.start + context.text.length)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    status = litryn_edit_expand_empty_scopes(request, &context, &start, &end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (context.visible_start == context.leaf_start && context.visible_end == context.leaf_end)
    {
        /* The existing structural clearer independently proves both exterior sides. */
        litryn_authored_edit_measurement component = {0};
        status = litryn_authored_paragraph_clear_stage(allocator, request, out_plan,
                                                       out_disposition, out_capability, &component);
        planned = status == LITRYN_OK;
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(&work, component);
        }
        if (status == LITRYN_OK && *out_plan != NULL)
        {
            litryn_authored_plan_draft_get((*out_plan))->measurement = work;
        }
        if (status == LITRYN_OK && out_measurement != NULL)
        {
            *out_measurement = work;
        }
        goto done;
    }
    size_t post = 0;
    size_t left_start = 0;
    size_t right_end = 0;
    bool before = false, after = false, left_space = false, right_space = false;
    size_t right_start = 0;
    for (size_t i = 0; i < context.block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_text_fragment fragment;
        status = litryn_authored_profile_projection_event(context.projection,
                                                          context.block.first_event + i, &event);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (event.kind != LITRYN_AUTHORED_PROFILE_TEXT_FRAGMENT)
        {
            continue;
        }
        status = litryn_authored_profile_projection_fragment(
            context.projection, context.block.first_event + i, &fragment);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (event.suppressed_prefix + event.suppressed_suffix == fragment.origin.length)
        {
            continue;
        }
        const size_t left = fragment.origin.start + event.suppressed_prefix - event.line_prefix;
        const size_t right = fragment.origin.start + fragment.origin.length -
                             event.suppressed_suffix +
                             (event.suppressed_suffix == 0 ? event.ordinary_extension : 0);
        const bool ordinary = fragment.kind == LITRYN_AUTHORED_TEXT_HORIZONTAL_WHITESPACE ||
                              fragment.kind == LITRYN_AUTHORED_TEXT_SOFT_WHITESPACE;
        if (right <= start)
        {
            before = true;
            post = right;
            left_space = ordinary;
            left_start = left;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char byte;
                const size_t end_literal =
                    fragment.origin.start + fragment.origin.length - event.suppressed_suffix;
                status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                 end_literal - 1, &byte, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                left_space = byte == ' ';
                left_start = end_literal - 1;
            }
        }
        if (left >= end)
        {
            after = true;
            right_start = left;
            if (!before)
            {
                post = left - (end - start);
            }
            right_space = ordinary;
            right_end = right;
            if (fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES)
            {
                unsigned char byte;
                status = litryn_edit_source_byte(request->source, request->expected_revision, left,
                                                 &byte, &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                right_space = byte == ' ';
                right_end = left + 1;
                if (right_end == fragment.origin.start + fragment.origin.length &&
                    event.suppressed_suffix == 0)
                {
                    right_end += event.ordinary_extension;
                }
            }
            break;
        }
    }
    if (!before && !after)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }

    /* Only source-contiguous surviving units can be re-spelled here. Shared
     * cross-scope whitespace remains a pre-commit refusal. */
    static const unsigned char space[] = "\\space{}";
    bool shield = right_space && (left_space || !before);
    if (shield)
    {
        if (right_start != end)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
        end = right_end;
    }
    if (!after && left_space)
    {
        if (post != start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
            goto done;
        }
        start = left_start;
        post = start + sizeof(space) - 1;
        shield = true;
    }
    /* Removing content between physical newlines must not introduce a blank
     * source line; wrapper removal is not Paragraph joining. */
    unsigned char left_byte = 0;
    unsigned char right_byte = 0;
    if (start > context.paragraph.start)
    {
        status = litryn_edit_source_byte(request->source, request->expected_revision, start - 1,
                                         &left_byte, &work);
    }
    if (status == LITRYN_OK && end < context.paragraph.start + context.paragraph.length)
    {
        status = litryn_edit_source_byte(request->source, request->expected_revision, end,
                                         &right_byte, &work);
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (left_byte == '\r' || left_byte == '\n' || right_byte == '\r' || right_byte == '\n')
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        &(litryn_authored_plan_edit){start, end - start, shield ? space : NULL,
                                     shield ? sizeof(space) - 1 : 0},
        1, start, end, post, 0,
        before ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        before ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
    planned = status == LITRYN_OK;
    if (status == LITRYN_OK && *out_disposition == LITRYN_AUTHORED_EDIT_PREPARED)
    {
        /* The complete envelope footprint, shielding and content-side post are
         * final. The outer stage still owns this plan until cleanup succeeds.
         * Paragraph-to-marker clearing took its separate branch above. */
        litryn_authored_plan_draft *draft = litryn_authored_plan_draft_get(*out_plan);
        draft->deletion_result = request->result;
        draft->deletion_owner = request->paragraph;
    }
done:
    litryn_authored_profile_projection_destroy(context.projection);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    /* A capable success must come from a planner that populated every staged
     * output; cleanup alone cannot publish a successful deletion. */
    return planned ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Stage all outputs until acquired contexts and finalized owned payload have
 * succeeded. A failed measurement merge cannot leak a partially returned plan. */
litryn_result litryn_authored_formatted_delete_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    bool retained_prefix, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (out_plan == NULL || out_disposition == NULL || out_capability == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    litryn_result status = plan_formatted_deletion(allocator, request, retained_prefix, &plan,
                                                   &disposition, &capability, &work);
    if (status != LITRYN_OK)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        return status;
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

/* Fixed-scope events prove the removable envelope. No displayed Text is copied
 * or concatenated, and source endpoints never become a generic edit selection. */
static litryn_result complete_clear_envelope(litryn_allocator allocator,
                                             const litryn_authored_paragraph_text_request *request,
                                             const litryn_authored_edit_caret endpoints[2],
                                             size_t *start, size_t *end,
                                             litryn_authored_edit_capability *capability,
                                             litryn_authored_edit_measurement *work)
{
    for (size_t i = 0; i < 2; ++i)
    {
        if (!litryn_source_id_equal(endpoints[i].source_id, request->source_id) ||
            endpoints[i].revision != request->expected_revision ||
            endpoints[i].affinity !=
                (i == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_authored_formatted_text context = {0};
    litryn_authored_edit_measurement acquired = {0};
    litryn_result status =
        litryn_authored_formatted_text_query(allocator, request, &context, capability, &acquired);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(work, acquired);
    }
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    if (endpoints[0].position != context.visible_start ||
        endpoints[1].position != context.visible_end ||
        context.visible_start >= context.visible_end)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    status = litryn_edit_clear_extent(request, &context, start, end, work, capability);

done:
    litryn_authored_profile_projection_destroy(context.projection);
    return status;
}

/* Structural half of complete-visible-content clearing. The editing adapter
 * certifies the extent through authentic cluster discovery or range validation. */
static litryn_result plan_paragraph_clear(litryn_allocator allocator,
                                          const litryn_authored_paragraph_text_request *request,
                                          const litryn_authored_edit_caret *complete,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_plan == NULL ||
        out_disposition == NULL || out_capability == NULL || request->replacement != NULL ||
        request->replacement_length != 0 ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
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
    if (request->selection.start > request->expected_length ||
        request->selection.length > request->expected_length - request->selection.start)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t start = request->selection.start;
    size_t end = start + request->selection.length;
    if (complete != NULL)
    {
        status =
            complete_clear_envelope(allocator, request, complete, &start, &end, &capability, &work);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    else
    {
        bool formatted = false;
        litryn_authored_delete_domain domain;
        status =
            litryn_authored_delete_domain_query(allocator, request, &domain, &capability, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            litryn_authored_formatted_text context = {0};
            litryn_authored_edit_measurement acquired = {0};
            status = litryn_authored_formatted_text_query(allocator, request, &context, &capability,
                                                          &acquired);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, acquired);
            }
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                litryn_authored_profile_projection_destroy(context.projection);
                goto done;
            }
            formatted = start == context.visible_start && end == context.visible_end &&
                        start == context.text.start &&
                        end == context.text.start + context.text.length;
            if (formatted)
            {
                status = litryn_edit_expand_empty_scopes(request, &context, &start, &end, &work,
                                                         &capability);
            }
            litryn_authored_profile_projection_destroy(context.projection);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            if (!formatted)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                goto done;
            }
        }
        if (start == end ||
            (!formatted && (start != domain.start + domain.suppressed_prefix ||
                            end != domain.end - domain.suppressed_suffix)) ||
            request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
            request->selection.end_affinity != LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    litryn_edit_paragraph_context paragraph = {0};
    status = litryn_edit_find_paragraph_context(request->syntax, request->result,
                                                request->paragraph, &paragraph, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    litryn_authored_paragraph_text_request removal = *request;
    removal.selection.start = start;
    removal.selection.length = end - start;
    if (litryn_edit_deletion_has_comment(&removal, &paragraph, &work))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
    const litryn_authored_text_edit_request text_request = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length};
    litryn_authored_paragraph_gap body = {0};
    size_t body_start;
    size_t body_end;
    status = position_body(&text_request, &body, &body_start, &body_end, &capability, &work);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    status = litryn_edit_position_slot(&text_request, &body, paragraph.origin.start, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    litryn_authored_handle actual;
    status = litryn_authored_result_child(request->result, body.body, body.slot, &actual);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!litryn_authored_handle_equal(actual, request->paragraph))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        goto done;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        const bool before = side == 0;
        const bool present = before ? body.slot != 0 : body.slot + 2 < body.slot_count;
        size_t bound = before ? body_start : body_end;
        if (present)
        {
            litryn_authored_handle neighbor;
            litryn_authored_origin origin;
            bool marker;
            status =
                position_gap_child(&text_request, body.body, before ? body.slot - 1 : body.slot + 1,
                                   &neighbor, &origin, &marker, &capability, &work);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            bound = before ? origin.start + origin.length : origin.start;
        }
        /* Include suppressed source formatting and exterior trivia. Proved
         * ordinary/marker neighbors or body delimiters bound the scan: no
         * comment, Content opener or opaque owner can be captured by the new
         * bodyless command. Its self-delimiting block role needs no padding. */
        const size_t from = before ? bound : end;
        const size_t to = before ? start : bound;
        bool whitespace, newline;
        if (from > to)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status = litryn_edit_whitespace_source_range(request->source, request->expected_revision,
                                                     from, to, before && from == 0, &whitespace,
                                                     &newline, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!whitespace)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            goto done;
        }
    }
    static const unsigned char marker[] = "\\blankline{}";
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        start, end, marker, sizeof(marker) - 1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, work, out_plan,
        out_disposition, out_capability, out_measurement);
    if (status == LITRYN_OK && *out_plan != NULL)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    return status;
done:
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                   out_measurement);
}

litryn_result litryn_authored_paragraph_clear_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_text_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    return plan_paragraph_clear(allocator, request, NULL, out_plan, out_disposition, out_capability,
                                out_measurement);
}

litryn_result litryn_authored_paragraph_clear_all_stage(
    litryn_allocator allocator, const litryn_authored_paragraph_clear_request *request,
    litryn_authored_text_edit_plan **out_plan, litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (request == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_authored_paragraph_text_request basis = {
        .source = request->source,
        .syntax = request->syntax,
        .result = request->result,
        .source_id = request->source_id,
        .expected_revision = request->expected_revision,
        .expected_length = request->expected_length,
        .paragraph = request->paragraph,
        .text = litryn_authored_handle_null()};
    return plan_paragraph_clear(allocator, &basis, request->endpoints, out_plan, out_disposition,
                                out_capability, out_measurement);
}

/* Validate a removable marker using its canonical owner/header, without copying
 * its spelling or confusing surviving comment-bearing markers with removals. */
static litryn_result correction_marker(litryn_allocator allocator,
                                       const litryn_authored_text_edit_request *request,
                                       litryn_authored_handle marker,
                                       litryn_authored_origin *out_origin,
                                       litryn_authored_edit_capability *capability,
                                       litryn_authored_edit_measurement *measurement)
{
    litryn_authored_profile_projection *projection = NULL;
    litryn_authored_profile_block block;
    litryn_authored_profile_context context;
    litryn_result status = litryn_edit_project_edit_content(
        request->content_scope, allocator, request->source, request->syntax, request->result,
        request->source_id, request->expected_revision, request->expected_length, marker,
        litryn_authored_handle_null(), &projection, &block, &context, measurement, capability);
    if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        if (block.kind != LITRYN_AUTHORED_PROFILE_ROOT_BLANKLINE)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
        }
        else
        {
            litryn_authored_handle body;
            litryn_authored_origin body_origin;
            size_t start;
            size_t end;
            size_t entry;
            size_t owner;
            status = litryn_edit_request_body(request, &body, &body_origin, &start, &end,
                                              capability, measurement);
            if (status == LITRYN_OK && *capability == LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                status = litryn_edit_profile_root_syntax_entry(
                    request->syntax, &block, &context, body_origin, &entry, &owner, measurement);
                if (status == LITRYN_OK)
                {
                    const litryn_syntax_record *wrapper =
                        litryn_syntax_record_at(request->syntax, entry);
                    for (size_t i = entry; i < entry + wrapper->as.node.entries; ++i)
                    {
                        const litryn_syntax_record *record =
                            litryn_syntax_record_at(request->syntax, i);
                        ++measurement->syntax_records_inspected;
                        if (record->type == LITRYN_SYNTAX_RECORD_NODE &&
                            record->as.node.kind == LITRYN_SYNTAX_COMMENT)
                        {
                            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
                            break;
                        }
                    }
                    *out_origin = context.whole_origin;
                }
            }
        }
    }
    litryn_authored_profile_projection_destroy(projection);
    return status;
}

litryn_result litryn_authored_content_blankline_query(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_content_scope scope, litryn_authored_origin *out_origin,
    litryn_authored_edit_capability *out_capability, litryn_authored_edit_measurement *out_work)
{
    if (!litryn_allocator_is_valid(allocator) || !request || !out_origin || !out_capability ||
        !scope.records || !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result status = litryn_edit_validate_text_request(request);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (request->expected_length > scope.bytes || request->syntax->records.count > scope.records)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_authored_text_edit_request r = *request;
    r.content_scope = &scope;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_origin origin = {0};
    size_t start;
    size_t end;
    status = litryn_edit_content_interior(&r, scope, &start, &end, &work, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = correction_marker(allocator, &r, r.target, &origin, &capability, &work);
    }
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
        (origin.start < start || origin.start > end || origin.length > end - origin.start))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (work.authored_records_inspected > scope.records ||
        work.syntax_records_inspected > scope.records || work.context_bytes_inspected > scope.bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        *out_origin = origin;
    }
    *out_capability = capability;
    if (out_work)
    {
        *out_work = work;
    }
    return LITRYN_OK;
}

/* Only direct terminal Paragraph trivia can join the block boundary. Inline
 * SoftWhitespace, wrapper closers, and forced-line formatting are never trimmed. */
static litryn_result correction_boundary_start(const litryn_authored_text_edit_request *request,
                                               litryn_authored_handle owner, size_t *start,
                                               litryn_authored_edit_capability *capability,
                                               litryn_authored_edit_measurement *work)
{
    litryn_edit_paragraph_context paragraph = {0};
    litryn_result status = litryn_edit_find_scoped_paragraph_context(
        request->syntax, request->result, owner, request->content_scope, &paragraph, work,
        capability);
    if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return status;
    }
    const litryn_syntax_record *root =
        litryn_syntax_record_at(request->syntax, paragraph.syntax_entry);
    size_t last = LITRYN_SYNTAX_NONE;
    for (size_t i = paragraph.syntax_entry + 1; i < paragraph.syntax_entry + root->as.node.entries;)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, i);
        ++work->syntax_records_inspected;
        if (record->type == LITRYN_SYNTAX_RECORD_NODE)
        {
            last = i;
            i += record->as.node.entries;
        }
        else
        {
            ++i;
        }
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, last);
    if (record == NULL || record->as.node.kind != LITRYN_SYNTAX_TRIVIA ||
        record->as.node.length == 0 || record->as.node.length > 2)
    {
        return LITRYN_OK;
    }
    size_t position = litryn_edit_record_start(request->syntax, last);
    if (position + record->as.node.length != *start)
    {
        return LITRYN_OK;
    }
    unsigned char bytes[2] = {0};
    for (size_t i = 0; i < record->as.node.length; ++i)
    {
        status = litryn_edit_source_byte(request->source, request->expected_revision, position + i,
                                         &bytes[i], work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    if ((record->as.node.length == 1 && (bytes[0] == '\r' || bytes[0] == '\n')) ||
        (record->as.node.length == 2 && bytes[0] == '\r' && bytes[1] == '\n'))
    {
        *start = position;
    }
    return LITRYN_OK;
}

litryn_result litryn_authored_paragraph_correction_stage(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request,
    litryn_authored_correction_direction direction,
    const litryn_authored_correction_text *retained_text,
    litryn_authored_correction_side out_sides[2], litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_sides == NULL ||
        out_plan == NULL || out_disposition == NULL || out_capability == NULL ||
        (direction != LITRYN_AUTHORED_CORRECTION_BACKWARD &&
         direction != LITRYN_AUTHORED_CORRECTION_FORWARD) ||
        request->replacement != NULL || request->replacement_length != 0 ||
        (retained_text != NULL && (request->target_kind != LITRYN_AUTHORED_EDIT_BLANKLINE ||
                                   !litryn_authored_handle_is_valid(retained_text->paragraph) ||
                                   !litryn_authored_handle_is_valid(retained_text->text))) ||
        (request->target_kind != LITRYN_AUTHORED_EDIT_PARAGRAPH_START &&
         request->target_kind != LITRYN_AUTHORED_EDIT_BLANKLINE) ||
        request->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
        request->line_ending > LITRYN_AUTHORED_EDIT_LINE_CR ||
        request->selection.start_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.start_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS ||
        request->selection.end_affinity < LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity > LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS)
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
    litryn_authored_correction_side sides[2] = {{.text = litryn_authored_handle_null()},
                                                {.text = litryn_authored_handle_null()}};
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement queried;
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    if (request->selection.length != 0 ||
        request->selection.start_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT ||
        request->selection.end_affinity != LITRYN_AUTHORED_EDIT_BEFORE_NEXT)
    {
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION, work, out_plan,
                                       out_disposition, out_capability, out_measurement);
    }
    const bool gap_target = request->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    litryn_authored_paragraph_gap gap = {0};
    size_t body_start;
    size_t body_end;
    status = position_body(request, &gap, &body_start, &body_end, &capability, &work);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    const bool backward = direction == LITRYN_AUTHORED_CORRECTION_BACKWARD;
    const size_t preferred = backward ? 0u : 1u;
    bool remove = !gap_target;
    size_t slot;
    litryn_authored_handle marker = request->target;
    litryn_authored_origin removed = {0};
    if (gap_target)
    {
        status = litryn_authored_paragraph_gap_query(request, true, request->selection.start, &gap,
                                                     &capability, &queried);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        status = litryn_edit_include_edit_measurement(&work, queried);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        slot = gap.slot;
        if (backward ? slot != 0 : slot + 1 < gap.slot_count)
        {
            bool is_marker;
            status = litryn_edit_position_child(request, gap.body, backward ? slot - 1 : slot,
                                                &marker, &removed, &is_marker, &capability, &work);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            remove = is_marker;
            if (remove && backward)
            {
                --slot;
            }
        }
    }
    else
    {
        status = litryn_edit_node_whole(request->result, marker, &removed);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (request->selection.start != removed.start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status = litryn_edit_position_slot(request, &gap, removed.start, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        slot = gap.slot;
    }
    if (remove)
    {
        status = correction_marker(allocator, request, marker, &removed, &capability, &work);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        litryn_authored_handle actual;
        status = litryn_authored_result_child(request->result, gap.body, slot, &actual);
        ++work.authored_records_inspected;
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!litryn_authored_handle_equal(actual, marker))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            goto done;
        }
    }
    litryn_authored_handle owners[2] = {0};
    litryn_authored_origin origins[2] = {0};
    bool markers[2] = {false, false};
    bool configuration_edges[2] = {false, false};
    size_t right_slot = slot + (remove ? 1u : 0u);
    bool present[2] = {slot != 0, right_slot + 1 < gap.slot_count};
    size_t start = remove ? removed.start : gap.position;
    size_t end = remove ? removed.start + removed.length : start;
    if (start < body_start || end > body_end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        if (present[side])
        {
            status = position_gap_child(request, gap.body, side == 0 ? slot - 1 : right_slot,
                                        &owners[side], &origins[side], &markers[side], &capability,
                                        &work);
            if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && markers[side])
            {
                litryn_authored_construct_info construct;
                status =
                    litryn_authored_result_construct(request->result, owners[side], &construct);
                ++work.authored_records_inspected;
                configuration_edges[side] =
                    status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT;
            }
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            if (!markers[side])
            {
                litryn_authored_node_info info;
                status = litryn_authored_result_node(request->result, owners[side], &info);
                ++work.authored_records_inspected;
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                bool sole = false;
                if (info.child_count == 1)
                {
                    status = litryn_authored_result_child(request->result, owners[side], 0,
                                                          &sides[side].text);
                    if (status == LITRYN_OK)
                    {
                        status =
                            litryn_authored_result_node(request->result, sides[side].text, &info);
                        ++work.authored_records_inspected;
                        sole = info.kind == LITRYN_AUTHORED_TEXT;
                    }
                    if (status != LITRYN_OK)
                    {
                        goto done;
                    }
                }
                if (!sole)
                {
                    sides[side].text = litryn_authored_handle_null();
                }
                const litryn_authored_paragraph_text_request neighbor = {
                    .source = request->source,
                    .syntax = request->syntax,
                    .result = request->result,
                    .source_id = request->source_id,
                    .expected_revision = request->expected_revision,
                    .expected_length = request->expected_length,
                    .paragraph = owners[side],
                    .text = sides[side].text};
                if (sole && !request->content_scope)
                {
                    status = litryn_authored_delete_domain_query(
                        allocator, &neighbor, &sides[side].domain, &capability, &queried);
                }
                else
                {
                    litryn_authored_formatted_text context = {0};
                    status = litryn_edit_scoped_formatted_text_query(
                        allocator, &neighbor, request->content_scope, &context, &capability,
                        &queried);
                    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
                    {
                        sides[side].projection = context.projection;
                        sides[side].text =
                            side == 0 ? context.visible_end_text : context.visible_start_text;
                        sides[side].domain = (litryn_authored_delete_domain){
                            .start = context.paragraph.start,
                            .end = context.paragraph.start + context.paragraph.length,
                            .suppressed_prefix = context.visible_start - context.paragraph.start,
                            .suppressed_suffix = context.paragraph.start +
                                                 context.paragraph.length - context.visible_end,
                            .projection = context.projection};
                    }
                }
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                status = litryn_edit_include_edit_measurement(&work, queried);
                if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
                {
                    goto done;
                }
            }
        }
        size_t from =
            side == 0 ? (present[0] ? origins[0].start + origins[0].length : body_start) : end;
        size_t to = side == 0 ? start : (present[1] ? origins[1].start : body_end);
        bool whitespace, newline;
        if (from > to)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status =
            litryn_edit_whitespace_source_range(request->source, request->expected_revision, from,
                                                to, from == 0, &whitespace, &newline, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
        if (!whitespace)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
            goto done;
        }
    }
    if (retained_text != NULL)
    {
        const size_t side = backward ? 1u : 0u;
        const litryn_authored_delete_domain domain = sides[side].domain;
        if (!present[side] || markers[side] ||
            !litryn_authored_handle_equal(owners[side], retained_text->paragraph) ||
            !litryn_authored_handle_equal(sides[side].text, retained_text->text) ||
            retained_text->position != (backward ? domain.start + domain.suppressed_prefix
                                                 : domain.end - domain.suppressed_suffix))
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    const bool selectable[2] = {present[0] && !configuration_edges[0],
                                present[1] && !configuration_edges[1]};
    litryn_authored_edit_post_kind kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    size_t post;
    if ((gap_target && (remove || !selectable[preferred])) || (!selectable[0] && !selectable[1]))
    {
        kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
        post = selectable[1] ? origins[1].start : configuration_edges[1] ? removed.start : body_end;
    }
    else
    {
        const size_t side = retained_text != NULL
                                ? (backward ? 1u : 0u)
                                : (selectable[preferred] ? preferred : 1u - preferred);
        if (markers[side])
        {
            kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
            post = origins[side].start;
        }
        else
        {
            litryn_authored_delete_domain domain = sides[side].domain;
            affinity =
                side == 0 ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
            post = side == 0 ? domain.end - domain.suppressed_suffix
                             : domain.start + domain.suppressed_prefix;
        }
    }
    unsigned char bytes[6];
    size_t length = 0;
    if (remove)
    {
        /* The exterior intervals were checked above against canonical siblings.
         * Include only their admitted ordinary trivia plus direct terminal CST
         * newline trivia. A leading BOM is source authority, never a separator. */
        start = present[0] ? origins[0].start + origins[0].length : body_start;
        end = present[1] ? origins[1].start : body_end;
        /* Retain all trivia on the configuration side of the marker. The
         * existing newline keeps its exact spelling and prevents name/suffix
         * capture. Only the marker and trivia toward retained Text are removed. */
        if (configuration_edges[0])
        {
            start = removed.start;
        }
        if (configuration_edges[1])
        {
            end = removed.start + removed.length;
        }
        if (present[0] && !markers[0])
        {
            status = correction_boundary_start(request, owners[0], &start, &capability, &work);
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
        }
        if (start == 0 && removed.start >= 3)
        {
            unsigned char bom[3];
            for (size_t i = 0; i < 3; ++i)
            {
                status = litryn_edit_source_byte(request->source, request->expected_revision, i,
                                                 &bom[i], &work);
                if (status != LITRYN_OK)
                {
                    goto done;
                }
            }
            if (bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf)
            {
                start = 3;
            }
        }
        bool need_separator =
            !markers[0] && !markers[1] &&
            ((present[0] && present[1]) ||
             (kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START && (present[0] || present[1])));
        if (need_separator)
        {
            size_t before;
            size_t after;
            status = position_newlines(request, start, present[0] ? origins[0].start : body_start,
                                       true, &before, &work);
            if (status == LITRYN_OK)
            {
                status = position_newlines(request, end, present[1] ? origins[1].start : body_end,
                                           false, &after, &work);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            unsigned char left = 0;
            unsigned char right = 0;
            if (start > body_start)
            {
                status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                 start - 1, &left, &work);
            }
            if (status == LITRYN_OK && end < body_end)
            {
                status = litryn_edit_source_byte(request->source, request->expected_revision, end,
                                                 &right, &work);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const unsigned char *ending;
            size_t width;
            litryn_edit_single_line_ending_bytes(request->line_ending, &ending, &width);
            size_t count = 0;
            size_t physical = before + after - (left == '\r' && right == '\n' ? 1u : 0u);
            while (physical < 2)
            {
                ++count;
                physical = before + after + count - (left == '\r' && ending[0] == '\n' ? 1u : 0u) -
                           (ending[width - 1] == '\r' && right == '\n' ? 1u : 0u);
                if (width > sizeof(bytes) - length)
                {
                    status = LITRYN_ERROR_OVERFLOW;
                    goto done;
                }
                memcpy(bytes + length, ending, width);
                length += width;
            }
        }
        if (post >= end)
        {
            if (post - (end - start) > SIZE_MAX - length)
            {
                status = LITRYN_ERROR_OVERFLOW;
                goto done;
            }
            post = post - (end - start) + length;
        }
    }
    const litryn_authored_plan_edit edit = {start, end - start, bytes, length};
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        &edit, 1, start, end, post, 0, affinity, affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
        out_measurement);
    if (status == LITRYN_OK)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind = kind;
        memcpy(out_sides, sides, sizeof(sides));
        return status;
    }
done:
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                   out_measurement);
}
