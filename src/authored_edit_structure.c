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

/* The comment holding the byte at `position`, if one does: its bytes [*start, *end). A comment
 * is a whole syntax leaf ending before its line ending, so a scan over trivia steps over it. */
static litryn_result comment_at(const litryn_authored_text_edit_request *request, size_t position,
                                bool *found, size_t *start, size_t *end,
                                litryn_authored_edit_measurement *measurement)
{
    size_t entry;
    *found = false;
    if (position >= request->syntax->source_length ||
        litryn_edit_leaf_at(request->syntax, position, &entry, measurement) != LITRYN_OK)
    {
        return LITRYN_OK;
    }
    const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, entry);
    if (record->as.node.kind != LITRYN_SYNTAX_COMMENT)
    {
        return LITRYN_OK;
    }
    *start = litryn_edit_record_start(request->syntax, entry);
    *end = *start + record->as.node.length;
    *found = true;
    return LITRYN_OK;
}

/* *at moves past the one line ending that starts there, before `end`. */
static litryn_result past_line_ending(const litryn_authored_text_edit_request *request, size_t end,
                                      size_t *at, litryn_authored_edit_measurement *measurement)
{
    unsigned char byte = 0;
    litryn_result status = litryn_edit_source_byte(request->source, request->expected_revision, *at,
                                                   &byte, measurement);
    const bool two = status == LITRYN_OK && byte == '\r';
    *at += status == LITRYN_OK && (two || byte == '\n');
    if (two && *at < end)
    {
        status = litryn_edit_source_byte(request->source, request->expected_revision, *at, &byte,
                                         measurement);
        *at += status == LITRYN_OK && byte == '\n';
    }
    return status;
}

/* Whether nothing in a body [*start, end) shows, so that it holds one empty line and one writing
 * position, which *start becomes: before its spaces and line endings, after the free anchors that
 * open it, each read again from its owner and its bytes, and below its last comment, whose line
 * holds nothing else. */
static litryn_result blank_body(const litryn_authored_text_edit_request *request,
                                const litryn_authored_paragraph_gap *gap, size_t *start, size_t end,
                                bool *out, litryn_authored_edit_measurement *measurement)
{
    size_t place = *start;
    bool anchors =
        gap->slot_count > 1 && request->target_kind == LITRYN_AUTHORED_EDIT_PARAGRAPH_START;
    *out = false;
    for (size_t at = place; at < end;)
    {
        unsigned char byte = ' ';
        litryn_result status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                       at, &byte, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n')
        {
            ++at;
            continue;
        }
        size_t past = at;
        if (byte == '\\' && anchors)
        {
            size_t cursor = place;
            status = litryn_authored_free_run(request, gap->body, end, &cursor, measurement);
            past = cursor > at ? cursor : at;
            anchors = false;
        }
        else if (byte == '-')
        {
            size_t from = 0;
            bool found = false;
            status = comment_at(request, at, &found, &from, &past, measurement);
            past = found && past < end ? past : at;
            status = status == LITRYN_OK && past != at
                         ? past_line_ending(request, end, &past, measurement)
                         : status;
        }
        if (status != LITRYN_OK || past == at)
        {
            return status;
        }
        at = place = past;
    }
    *out = gap->slot_count > 1 || place != *start;
    *start = *out ? place : *start;
    return LITRYN_OK;
}

/* Whether [from, to) holds only whitespace and whole comment lines (an initial BOM too when
 * `bom`), and whether a comment is among them (`comment` optional): trivia beside a paragraph,
 * which keeps every byte where it is. A comment line is no barrier to placing a paragraph or a
 * marker beside it, or to deleting one (EDITING "Comment lines in text"). */
static litryn_result trivia_source_range(const litryn_authored_text_edit_request *request,
                                         size_t from, size_t to, bool bom, bool *out, bool *comment,
                                         litryn_authored_edit_measurement *measurement)
{
    *out = true;
    if (comment)
    {
        *comment = false;
    }
    size_t position = from;
    if (bom && from == 0 && to >= 3)
    {
        bool whitespace = false, newline = false;
        litryn_result status =
            litryn_edit_whitespace_source_range(request->source, request->expected_revision, 0, 3,
                                                true, &whitespace, &newline, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        position = whitespace ? 3 : 0;
    }
    while (position < to)
    {
        /* The whitespace run first, then a comment opening where it ends. */
        size_t next = position;
        while (next < to)
        {
            unsigned char byte;
            litryn_result status = litryn_edit_source_byte(
                request->source, request->expected_revision, next, &byte, measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
            {
                break;
            }
            ++next;
        }
        if (next == to)
        {
            return LITRYN_OK;
        }
        bool found;
        size_t start = 0;
        size_t end = 0;
        litryn_result status = comment_at(request, next, &found, &start, &end, measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (!found || start != next || end > to)
        {
            *out = false;
            return LITRYN_OK;
        }
        if (comment)
        {
            *comment = true;
        }
        position = end;
    }
    return LITRYN_OK;
}

/* Count physical line endings next to the insertion, stopping at `cap` or at the
 * nearest byte that is neither whitespace nor a comment's. A comment line is no blank
 * line (EDITING "Marker correction"): the line endings on its two sides are separate runs, and the
 * count is the longest run, so a blank line beyond a comment line separates as one
 * beside the insertion does. The caller has already proved its owning bounds. CRLF
 * remains indivisible and all reads are included in planner measurements. */
static litryn_result newlines_upto(const litryn_authored_text_edit_request *request,
                                   size_t position, size_t limit, bool before, size_t cap,
                                   size_t *count, litryn_authored_edit_measurement *measurement)
{
    unsigned char previous = 0;
    size_t run = 0;
    *count = 0;
    while (position != limit && *count < cap)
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
            bool found;
            size_t start = 0;
            size_t end = 0;
            status = comment_at(request, before ? position - 1 : position, &found, &start, &end,
                                measurement);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (!found || (before ? start < limit : end > limit))
            {
                break;
            }
            position = before ? start : end;
            previous = 0;
            run = 0;
            continue;
        }
        if ((byte == '\r' || byte == '\n') &&
            !(before ? byte == '\r' && previous == '\n' : byte == '\n' && previous == '\r'))
        {
            ++run;
            *count = run > *count ? run : *count;
        }
        previous = byte;
        position = before ? position - 1 : position + 1;
    }
    return LITRYN_OK;
}

static litryn_result position_newlines(const litryn_authored_text_edit_request *request,
                                       size_t position, size_t limit, bool before, size_t *count,
                                       litryn_authored_edit_measurement *measurement)
{
    return newlines_upto(request, position, limit, before, 2, count, measurement);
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
    if (request == NULL || request->content_scope == NULL || out_gap == NULL ||
        out_capability == NULL || out_measurement == NULL)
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
    bool blank = false;
    status = position_body(request, &gap, &start, &end, &capability, &measurement);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* Spaces or blank lines alone: one slot at the body's start, so that what is typed stands
     * before them, where its first letter shows. */
    status = blank_body(request, &gap, &start, end, &blank, &measurement);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    gap.slot_count = blank ? 1 : gap.slot_count;
    gap.slot = key;
    if (by_position && blank)
    {
        gap.slot = 0;
    }
    else if (by_position)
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
    gap.position = blank ? gap.start : gap.end;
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
 * source braces are never treated as paragraph evidence, and a comment line
 * beside the insertion stays where it is (the insertion goes after it). */
/* A comment opens only as a line's first text (FRONTEND "Comments and Lua"): a payload written
 * where one opens ends its line, so the comment stays one. `suffix` becomes `lines` line
 * endings, written before the comment, when one opens at `end`: the payload's paragraph is then
 * separated from what follows by them, the comment on its own line after it (Enter at the end of
 * a paragraph whose comment line follows it writes its marker before the comment). */
static litryn_result comment_follows(const litryn_authored_text_edit_request *request, size_t end,
                                     size_t *suffix, size_t lines,
                                     litryn_authored_edit_measurement *measurement)
{
    bool found;
    size_t start = 0;
    size_t stop = 0;
    const litryn_result status = comment_at(request, end, &found, &start, &stop, measurement);
    if (status == LITRYN_OK && found && start == end)
    {
        *suffix = lines;
    }
    return status;
}

/* Whether `child` is text holding only spaces and line endings. */
static litryn_result blank_child(const litryn_authored_text_edit_request *request,
                                 litryn_authored_handle child, bool *out,
                                 litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_authored_origin whole;
    litryn_result status = litryn_authored_result_node(request->result, child, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_TEXT)
    {
        return status;
    }
    status = litryn_edit_node_whole(request->result, child, &whole);
    ++work->authored_records_inspected;
    return status == LITRYN_OK && !whole.source_entry
               ? litryn_edit_blank_to_edge(request, whole.start, whole.start + whole.length, out,
                                           work)
               : status;
}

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
    if (request->content_scope && request->content_scope->bare)
    {
        return LITRYN_OK;
    }
    bool blank;
    status = blank_body(request, &gap, &body_start, body_end, &blank, measurement);
    if (status != LITRYN_OK || blank)
    {
        return status;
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
    /* Blank text a block's body holds there is only the ending of the line before the place. */
    for (bool blank_text = true; blank_text && left_slot != 0; left_slot -= blank_text)
    {
        litryn_authored_handle child;
        status = litryn_authored_result_child(request->result, gap.body, left_slot - 1, &child);
        status =
            status == LITRYN_OK ? blank_child(request, child, &blank_text, measurement) : status;
        if (status != LITRYN_OK)
        {
            return status;
        }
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
            /* The spaces of a brace's own line may be a child of the body: no paragraph is there,
             * so none is parted from the payload. Read only where it decides. */
            const bool outer = before ? slot == 1 : slot + 2 == gap.slot_count;
            const size_t edge = bound;
            bool vacant = false;
            if ((before && origin.start + origin.length > start) || (!before && origin.start < end))
            {
                status = outer ? litryn_edit_blank_to_edge(request, before ? start : end, edge,
                                                           &vacant, measurement)
                               : LITRYN_OK;
                if (status == LITRYN_OK && vacant)
                {
                    continue;
                }
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
                return status;
            }
            bound = origin.start;
            bool whitespace;
            status = trivia_source_range(request, before ? origin.start + origin.length : end,
                                         before ? start : origin.start, false, &whitespace, NULL,
                                         measurement);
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
            if (before && lines < required)
            {
                /* Objects standing free take no room: the text is on the line after one on a line
                 * of its own, and right after one starting its line. */
                size_t first;
                status = litryn_authored_free_before(request, gap.body, start, true, &first,
                                                     measurement);
                if (status == LITRYN_OK && first == start)
                {
                    bool starts = false;
                    status = litryn_authored_free_before(request, gap.body, start, false, &first,
                                                         measurement);
                    size_t above = 0;
                    if (status == LITRYN_OK && first < start)
                    {
                        status = position_newlines(request, first, body_start, true, &above,
                                                   measurement);
                        starts = above > 1;
                        status = status == LITRYN_OK && !starts
                                     ? litryn_edit_blank_to_edge(request, first, body_start,
                                                                 &starts, measurement)
                                     : status;
                    }
                    required = starts ? 0 : required;
                }
                else
                {
                    required = 1;
                }
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
            const size_t missing = lines < required ? required - lines : 0;
            status = outer && missing ? litryn_edit_blank_to_edge(request, before ? start : end,
                                                                  edge, &vacant, measurement)
                                      : LITRYN_OK;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (vacant)
            {
                continue;
            }
            if (before)
            {
                *prefix = missing;
            }
            else
            {
                *suffix = missing;
                /* A comment opening where the payload ends: the line endings it needs are
                 * written before the comment, together (comment_follows). */
                status = comment_follows(request, end, suffix, missing ? required : 1, measurement);
                if (status != LITRYN_OK)
                {
                    return status;
                }
            }
        }
        else
        {
            bool whitespace;
            status = trivia_source_range(request, before ? bound : end, before ? start : bound,
                                         before && bound == 0, &whitespace, NULL, measurement);
            if (status == LITRYN_OK && !before)
            {
                status = comment_follows(request, end, suffix, 1, measurement);
            }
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

/* Structural composition for Enter: borrow the same validated request and
 * supplied emitted spelling; current body/neighbor checks remain here. These
 * routines own temporary candidate storage and release it on every exit.
 * Success transfers one finalized plan to the caller; no source commit occurs.
 * Measurement is an operation-local value. Inputs need survive only this call. */
/* What follows the payload: the line endings it needs (NEEDED), a paragraph opened past it
 * (GAP), or the line endings already written there, which set a marker apart from what follows
 * and so set a new marker written after it apart as well (KEPT). */
typedef enum
{
    FOLLOWING_NEEDED,
    FOLLOWING_GAP,
    FOLLOWING_KEPT
} following_bytes;

static litryn_result litryn_edit_position_plan(
    litryn_allocator allocator, const litryn_authored_text_edit_request *request, size_t start,
    size_t end, const unsigned char *payload, size_t payload_length, following_bytes following,
    litryn_authored_edit_measurement measurement, litryn_authored_text_edit_plan **out_plan,
    litryn_authored_edit_disposition *out_disposition,
    litryn_authored_edit_capability *out_capability,
    litryn_authored_edit_measurement *out_measurement, size_t *out_payload_length)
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
    if (following == FOLLOWING_KEPT)
    {
        suffix = 0;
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
    if (following == FOLLOWING_GAP)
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
    /* An atom written ends its name by itself before what follows it. */
    const size_t written = n;
    status =
        litryn_edit_end_atoms_at(request->source, request->expected_revision,
                                 request->expected_length, end, bytes, &n, &caret, &measurement);
    if (status != LITRYN_OK)
    {
        litryn_deallocate(allocator, bytes, capacity, 1);
        return status;
    }
    if (out_payload_length != NULL)
    {
        *out_payload_length = payload_length - (written - n);
    }
    if (following == FOLLOWING_GAP)
    {
        caret = n;
    }
    status = litryn_authored_plan_single(
        allocator,
        (litryn_authored_plan_basis){request->source, request->source_id,
                                     request->expected_revision, request->expected_length},
        start, end, bytes, n, caret,
        following == FOLLOWING_GAP ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                   : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        measurement, out_plan, out_disposition, out_capability, out_measurement);
    litryn_deallocate(allocator, bytes, capacity, 1);
    if (status == LITRYN_OK && following == FOLLOWING_GAP && *out_plan != NULL)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
}

/* Enter may adopt an already proved gap without changing source or publication. */
static litryn_result litryn_edit_position_after(litryn_allocator allocator,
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
    if (status == LITRYN_OK && *out_plan != NULL)
    {
        litryn_authored_plan_draft_get((*out_plan))->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;
    }
    return status;
refused:
    return litryn_edit_unsupported(capability, measurement, out_plan, out_disposition,
                                   out_capability, out_measurement);
}

static litryn_result marker_plan(litryn_allocator allocator,
                                 const litryn_authored_text_edit_request *request, size_t position,
                                 following_bytes following, litryn_authored_edit_measurement work,
                                 litryn_authored_text_edit_plan **out_plan,
                                 litryn_authored_edit_disposition *out_disposition,
                                 litryn_authored_edit_capability *out_capability,
                                 litryn_authored_edit_measurement *out_work)
{
    static const unsigned char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
    size_t written = 0;
    litryn_result status = litryn_edit_position_plan(
        allocator, request, position, position, marker, sizeof(marker) - 1, following, work,
        out_plan, out_disposition, out_capability, out_work, &written);
    if (status == LITRYN_OK && *out_plan)
    {
        litryn_authored_edit_post_selection *post =
            &litryn_authored_plan_draft_get(*out_plan)->post_selection;
        post->start -= written;
        post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    return status;
}

litryn_result litryn_edit_position_marker(litryn_allocator allocator,
                                          const litryn_authored_text_edit_request *request,
                                          size_t position, litryn_authored_edit_measurement work,
                                          litryn_authored_text_edit_plan **out_plan,
                                          litryn_authored_edit_disposition *out_disposition,
                                          litryn_authored_edit_capability *out_capability,
                                          litryn_authored_edit_measurement *out_work)
{
    return marker_plan(allocator, request, position, FOLLOWING_NEEDED, work, out_plan,
                       out_disposition, out_capability, out_work);
}

/* Marker planning borrows a request already checked for metadata, association
 * and literal validity, and additionally proves current structure. Each owns/releases its
 * candidate/projection on all exits; only finalized owned plans escape. Inputs
 * need live source/syntax/result until return; plans retain no temporary pointers.
 * Failure leaves caller outputs unchanged. No source publication occurs here. */
static litryn_result litryn_edit_plan_blankline(litryn_allocator allocator,
                                                const litryn_authored_text_edit_request *request,
                                                bool enter,
                                                litryn_authored_text_edit_plan **out_plan,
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
                ? marker_plan(allocator, request, marker_end, FOLLOWING_KEPT, measurement, out_plan,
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
                                       encoded, length, FOLLOWING_NEEDED, measurement, out_plan,
                                       out_disposition, out_capability, out_measurement, NULL);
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
    if (!litryn_allocator_is_valid(allocator) || request == NULL ||
        request->content_scope == NULL || out_plan == NULL || out_disposition == NULL ||
        out_capability == NULL ||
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
        static const unsigned char marker[] = "\\blankline" LITRYN_EDIT_NAME_END;
        return litryn_edit_position_plan(allocator, request, gap.position, gap.position, marker,
                                         sizeof(marker) - 1, FOLLOWING_GAP, measurement, out_plan,
                                         out_disposition, out_capability, out_measurement, NULL);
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
                                       length, FOLLOWING_NEEDED, measurement, out_plan,
                                       out_disposition, out_capability, out_measurement, NULL);
    litryn_deallocate(allocator, encoded, capacity, 1);
    return status;
}

/* Validate a removable marker using its canonical owner/header, without copying its spelling. */
static litryn_result correction_marker(litryn_allocator allocator,
                                       const litryn_authored_text_edit_request *request,
                                       litryn_authored_handle marker,
                                       litryn_authored_origin *out_origin,
                                       litryn_authored_edit_capability *capability,
                                       litryn_authored_edit_measurement *measurement)
{
    /* A \\break goes whole, its options with it (LANGUAGE "\\break"). */
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(request->result, marker, &info);
    ++measurement->authored_records_inspected;
    if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(request->result, marker, &construct);
        if (status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_BREAK)
        {
            if (!construct.complete || info.child_count || info.issue_count)
            {
                *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
                return LITRYN_OK;
            }
            return litryn_edit_node_whole(request->result, marker, out_origin);
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_profile_projection *projection = NULL;
    litryn_authored_profile_block block;
    litryn_authored_profile_context context;
    status = litryn_edit_project_edit_content(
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
                    /* Only the marker's own spelling goes, which holds no comment (an argument
                     * list makes no valid marker); a comment line beside it stays. */
                    *out_origin = context.whole_origin;
                }
            }
        }
    }
    litryn_authored_profile_projection_destroy(projection);
    return status;
}

litryn_result litryn_edit_marker_scope(const litryn_authored_text_edit_request *request,
                                       litryn_authored_content_scope scope, size_t *start,
                                       size_t *end, litryn_authored_edit_capability *capability,
                                       litryn_authored_edit_measurement *work)
{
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
    return litryn_edit_content_interior(&r, scope, start, end, work, capability);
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
    litryn_authored_text_edit_request r = *request;
    r.content_scope = &scope;
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_origin origin = {0};
    size_t start;
    size_t end;
    litryn_result status =
        litryn_edit_marker_scope(request, scope, &start, &end, &capability, &work);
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

/* Whether a paragraph's first (`first`) or last child is a \\block, a \\quote or a heading, which
 * ends the paragraph before it and starts the one after it wherever it is written (LANGUAGE
 * "Blocks inside a paragraph"): one line ending sets it apart. */
static litryn_result correction_block_edge(const litryn_authored_text_edit_request *request,
                                           litryn_authored_handle paragraph, bool first, bool *out,
                                           litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(request->result, paragraph, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || !info.child_count)
    {
        return status;
    }
    litryn_authored_handle child = paragraph;
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
    {
        status = litryn_authored_result_child(request->result, paragraph,
                                              first ? 0 : info.child_count - 1, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(request->result, child, &info);
        }
        work->authored_records_inspected += 2;
    }
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        return status;
    }
    litryn_authored_construct_info construct;
    status = litryn_authored_result_construct(request->result, child, &construct);
    ++work->authored_records_inspected;
    *out = status == LITRYN_OK && construct.complete &&
           (construct.core_form == LITRYN_AUTHORED_CORE_BLOCK ||
            construct.core_form == LITRYN_AUTHORED_CORE_HEADING);
    return status;
}

/* Moves `*at` before the one line ending ending there, not past `floor`: the one a paragraph of
 * calls alone, whose last line it ends, holds. */
static litryn_result line_ending_before(const litryn_authored_text_edit_request *request,
                                        size_t floor, size_t *at,
                                        litryn_authored_edit_measurement *work)
{
    unsigned char last = 0;
    unsigned char before = 0;
    litryn_result r = *at > floor
                          ? litryn_edit_source_byte(request->source, request->expected_revision,
                                                    *at - 1, &last, work)
                          : LITRYN_OK;
    if (r == LITRYN_OK && last == '\n' && *at - floor > 1)
    {
        r = litryn_edit_source_byte(request->source, request->expected_revision, *at - 2, &before,
                                    work);
    }
    if (r == LITRYN_OK)
    {
        *at -= last == '\n' && before == '\r' ? 2 : last == '\n' || last == '\r' ? 1 : 0;
    }
    return r;
}

/* Whether a paragraph holds complete calls only and no text of its own (a figure, a table or an
 * equation on its own lines): a neighbour the caret does not go into. */
static litryn_result correction_opaque(const litryn_authored_text_edit_request *request,
                                       litryn_authored_handle paragraph, bool *out,
                                       litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info info;
    litryn_result status = litryn_authored_result_node(request->result, paragraph, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_PARAGRAPH || !info.child_count)
    {
        return status;
    }
    bool opaque = true;
    for (size_t c = 0; status == LITRYN_OK && opaque && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_node_info held;
        status = litryn_authored_result_child(request->result, paragraph, c, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(request->result, child, &held);
        }
        work->authored_records_inspected += 2;
        litryn_authored_construct_info construct = {0};
        if (status == LITRYN_OK && held.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            status = litryn_authored_result_construct(request->result, child, &construct);
            ++work->authored_records_inspected;
        }
        opaque = status == LITRYN_OK && held.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
                 construct.complete;
    }
    *out = status == LITRYN_OK && opaque;
    return status;
}

/* Whether a body child other than the one at `skip` takes a caret: a paragraph of text or text a
 * block's body holds directly, or a construct holding one (litryn_authored_block_neighbour). */
static litryn_result body_other_place(const litryn_authored_text_edit_request *request,
                                      litryn_authored_handle body, size_t skip, bool *out,
                                      litryn_authored_edit_measurement *work)
{
    *out = false;
    litryn_authored_node_info held;
    litryn_result status = litryn_authored_result_node(request->result, body, &held);
    ++work->authored_records_inspected;
    for (size_t i = 0; status == LITRYN_OK && !*out && i < held.child_count; ++i)
    {
        if (i == skip)
        {
            continue;
        }
        litryn_authored_handle child;
        litryn_authored_node_info info;
        status = litryn_authored_result_child(request->result, body, i, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(request->result, child, &info);
        }
        work->authored_records_inspected += 2;
        if (status != LITRYN_OK)
        {
            break;
        }
        if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
        {
            bool opaque = false;
            status = correction_opaque(request, child, &opaque, work);
            *out = !opaque;
        }
        else if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
        {
            litryn_authored_construct_info construct;
            status = litryn_authored_result_construct(request->result, child, &construct);
            ++work->authored_records_inspected;
            const litryn_authored_core_form core = construct.core_form;
            *out = status == LITRYN_OK &&
                   litryn_authored_block_neighbour(core, LITRYN_AUTHORED_HOLDS_CARET);
        }
        else
        {
            /* Text a block's body holds directly, a wrapper of it or a separator's line. */
            bool blank = false;
            status = blank_child(request, child, &blank, work);
            *out = !blank && info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
        }
    }
    return status;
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
    bool breaks[2] = {false, false};
    size_t right_slot = slot + (remove ? 1u : 0u);
    bool present[2] = {slot != 0, right_slot + 1 < gap.slot_count};
    bool commented[2] = {false, false};
    bool opaque[2] = {false, false};
    size_t start = remove ? removed.start : gap.position;
    size_t end = remove ? removed.start + removed.length : start;
    if (start < body_start || end > body_end)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        goto done;
    }
    /* A block's body holds its paragraph separators among its children: the neighbours are the
     * paragraphs or markers past them. */
    size_t neighbours[2] = {slot - (present[0] ? 1u : 0u), right_slot};
    for (size_t side = 0; status == LITRYN_OK && side < 2; ++side)
    {
        while (present[side])
        {
            litryn_authored_handle child;
            litryn_authored_node_info info;
            status =
                litryn_authored_result_child(request->result, gap.body, neighbours[side], &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(request->result, child, &info);
            }
            work.authored_records_inspected += 2;
            if (status != LITRYN_OK || info.kind != LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                break;
            }
            if (side == 0)
            {
                present[0] = neighbours[0] != 0;
                neighbours[0] -= present[0] ? 1u : 0u;
            }
            else
            {
                present[1] = neighbours[1] + 2 < gap.slot_count;
                neighbours[1] += present[1] ? 1u : 0u;
            }
        }
    }
    if (status != LITRYN_OK)
    {
        goto done;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        if (present[side])
        {
            status = position_gap_child(request, gap.body, neighbours[side], &owners[side],
                                        &origins[side], &markers[side], &capability, &work);
            if (status == LITRYN_OK &&
                capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY &&
                request->content_scope)
            {
                /* A block's body holds its paragraphs' text directly: text beside the marker
                 * there stays as written and takes no caret, which goes to the other side. */
                litryn_authored_node_info info;
                status = litryn_authored_result_node(request->result, owners[side], &info);
                ++work.authored_records_inspected;
                if (status == LITRYN_OK && info.kind == LITRYN_AUTHORED_TEXT && !info.issue_count)
                {
                    capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                    opaque[side] = true;
                }
            }
            if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && !markers[side])
            {
                /* A block written as the body's child (a list, a heading) stays as written and
                 * takes no caret either. */
                litryn_authored_node_info info;
                status = litryn_authored_result_node(request->result, owners[side], &info);
                ++work.authored_records_inspected;
                opaque[side] = opaque[side] || (status == LITRYN_OK &&
                                                info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION);
            }
            if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE && markers[side])
            {
                litryn_authored_construct_info construct;
                status =
                    litryn_authored_result_construct(request->result, owners[side], &construct);
                ++work.authored_records_inspected;
                configuration_edges[side] =
                    status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_DOCUMENT;
                breaks[side] =
                    status == LITRYN_OK && construct.core_form == LITRYN_AUTHORED_CORE_BREAK;
            }
            if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
            {
                goto done;
            }
            if (!markers[side] && !opaque[side])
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
                bool whole = false; /* Blocks alone: below. */
                if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
                {
                    status = correction_opaque(request, owners[side], &whole, &work);
                }
                if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE &&
                    !whole && request->content_scope &&
                    !litryn_authored_handle_is_valid(neighbor.text))
                {
                    /* Several paragraphs in the source paragraph (a block's body beside its
                     * text): the one beside the marker. */
                    litryn_authored_paragraph_text_request seam = neighbor;
                    status = litryn_edit_seam_text(request->result, owners[side], side == 0,
                                                   &seam.text, &work);
                    litryn_authored_formatted_text context = {0};
                    if (status == LITRYN_OK && litryn_authored_handle_is_valid(seam.text))
                    {
                        capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                        status = litryn_edit_scoped_formatted_text_query(
                            allocator, &seam, request->content_scope, &context, &capability,
                            &queried);
                        if (status == LITRYN_OK)
                        {
                            status = litryn_edit_include_edit_measurement(&work, queried);
                        }
                    }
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
                if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE)
                {
                    /* A figure, table or equation paragraph: no text to project, nor to take the
                     * caret, which goes to the other side. */
                    status = correction_opaque(request, owners[side], &opaque[side], &work);
                    if (status == LITRYN_OK && opaque[side])
                    {
                        capability = LITRYN_AUTHORED_EDIT_CAPABLE;
                        sides[side] = (litryn_authored_correction_side){0};
                    }
                }
                if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
                {
                    goto done;
                }
            }
        }
        size_t from =
            side == 0 ? (present[0] ? origins[0].start + origins[0].length : body_start) : end;
        size_t to = side == 0 ? start : (present[1] ? origins[1].start : body_end);
        bool whitespace;
        if (from > to)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
        status =
            trivia_source_range(request, from, to, from == 0, &whitespace, &commented[side], &work);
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
    const bool selectable[2] = {present[0] && !configuration_edges[0] && !opaque[0],
                                present[1] && !configuration_edges[1] && !opaque[1]};
    /* A `\\break` beside it is a marker the caret may stand at, but no place to type. */
    bool other_place = true;
    if (remove && retained_text == NULL && (present[0] || present[1]) &&
        !(selectable[0] && !breaks[0]) && !(selectable[1] && !breaks[1]))
    {
        status = body_other_place(request, gap.body, slot, &other_place, &work);
        if (status != LITRYN_OK)
        {
            goto done;
        }
    }
    if (!other_place)
    {
        /* An empty paragraph whose body holds nothing else to type in (only objects,
         * configuration or a declared command's output) is the one line left beside them: the
         * key changes nothing, as at a story's edge. */
        for (size_t i = 0; i < 2; ++i)
        {
            litryn_authored_profile_projection_destroy(sides[i].projection);
        }
        out_sides[0] = out_sides[1] =
            (litryn_authored_correction_side){.text = litryn_authored_handle_null()};
        *out_plan = NULL;
        *out_disposition = LITRYN_AUTHORED_EDIT_NOOP;
        *out_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        if (out_measurement)
        {
            *out_measurement = work;
        }
        return LITRYN_OK;
    }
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
        /* A comment line beside the marker keeps its side's trivia whole, so it stays on its
         * own line where it was. */
        if (commented[0])
        {
            start = removed.start;
        }
        if (commented[1])
        {
            end = removed.start + removed.length;
        }
        if (opaque[0] && start == origins[0].start + origins[0].length)
        {
            status = line_ending_before(request, origins[0].start, &start, &work);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
        if (present[0] && !markers[0] && !opaque[0])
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
        /* The marker goes with the line endings on one side, the other side's staying as they
         * are written when they set its neighbours apart (two, one beside a block, none at the
         * body's edge): the fewer, else the shorter; between two paragraphs, where Enter writes
         * a blank line, the more (a line ending past the blank line is a space written as one,
         * `for⏎⏎⏎\blankline⏎⏎each`). So it takes back exactly the empty paragraph Enter wrote,
         * beside a block and at the story's ends too (EDITING "Enter"). */
        bool kept = false;
        if ((present[0] || present[1]) && !commented[0] && !commented[1] &&
            !configuration_edges[0] && !configuration_edges[1])
        {
            size_t lines[2] = {0, 0};
            bool blocks[2] = {false, false};
            /* Three tell a blank line and a line ending past it from a blank line alone. */
            status = newlines_upto(request, removed.start, body_start, true, 3, &lines[0], &work);
            if (status == LITRYN_OK)
            {
                status = newlines_upto(request, removed.start + removed.length, body_end, false, 3,
                                       &lines[1], &work);
            }
            if (status == LITRYN_OK && present[0])
            {
                status = correction_block_edge(request, owners[0], false, &blocks[0], &work);
            }
            if (status == LITRYN_OK && present[1])
            {
                status = correction_block_edge(request, owners[1], true, &blocks[1], &work);
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const size_t need = !present[0] || !present[1] ? 0u : blocks[0] || blocks[1] ? 1u : 2u;
            /* With as many on each side, the shorter side stays. */
            const bool right = lines[1] == lines[0]
                                   ? end - (removed.start + removed.length) <= removed.start - start
                                   : (need == 2) == (lines[1] > lines[0]);
            if (right && lines[1] >= need)
            {
                end = removed.start + removed.length;
                kept = true;
            }
            else if (lines[0] >= need)
            {
                start = removed.start;
                kept = true;
            }
        }
        bool need_separator =
            !kept && !markers[0] && !markers[1] &&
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
        if (opaque[0] && !length && start == origins[0].start + origins[0].length && start < end)
        {
            /* A construct's line ends after it, where its caret stands: the same line ending after
             * the marker goes instead, the bytes left alike. */
            litryn_authored_node_info info;
            status = litryn_authored_result_node(request->result, owners[0], &info);
            ++work.authored_records_inspected;
            unsigned char held[2] = {0, 0};
            unsigned char after[2] = {0, 0};
            const size_t width = end - start >= 2 && body_end - end >= 2 ? 2u : 1u;
            for (size_t i = 0; status == LITRYN_OK && i < width && end + i < body_end; ++i)
            {
                status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                 start + i, &held[i], &work);
                if (status == LITRYN_OK)
                {
                    status = litryn_edit_source_byte(request->source, request->expected_revision,
                                                     end + i, &after[i], &work);
                }
            }
            if (status != LITRYN_OK)
            {
                goto done;
            }
            const size_t ending = held[0] == '\r' && held[1] == '\n'   ? 2u
                                  : held[0] == '\n' || held[0] == '\r' ? 1u
                                                                       : 0u;
            if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && ending &&
                ending <= body_end - end && !memcmp(held, after, ending))
            {
                start += ending;
                end += ending;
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
        /* The batch may refuse the result, publishing no plan. */
        if (*out_plan != NULL)
        {
            litryn_authored_plan_draft_get((*out_plan))->post_selection.kind = kind;
        }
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
