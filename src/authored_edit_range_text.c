/* Text replaced, deleted or broken across a range, and the splices of document text it needs. */
#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "authored_wrapper.h"
#include <string.h>

/* The atoms these planners write, each ended until end_atoms drops the end where nothing would
 * continue its name. */
static const unsigned char SPACE[] = "\\space" LITRYN_EDIT_NAME_END;
static const unsigned char BLANKLINE[] = "\\blankline" LITRYN_EDIT_NAME_END;

/* Ends the atoms of a plan's edits, the last first so each reads what follows it as written:
 * edits[own] holds the planner's own bytes [0, written) and a marker from *marker to its end (none
 * when SIZE_MAX), with retained headers between them; every other edit is one atom. */
static litryn_result end_atoms(const litryn_authored_paragraph_text_request *r,
                               litryn_authored_plan_edit *edits, size_t count, size_t own,
                               unsigned char *payload, size_t written, size_t *marker,
                               litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    for (size_t k = count; status == LITRYN_OK && k-- > 0;)
    {
        if (k != own)
        {
            status = litryn_edit_end_planned_atom(r->source, r->expected_revision,
                                                  r->expected_length, edits, count, k, work);
            continue;
        }
        size_t to = edits[k].insert_length;
        if (*marker != SIZE_MAX)
        {
            status =
                litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                              edits, count, k, payload, *marker, &to, NULL, work);
        }
        to = written;
        status = status == LITRYN_OK && written != 0
                     ? litryn_edit_end_planned_atoms(
                           r->source, r->expected_revision, r->expected_length, edits, count, k,
                           payload, 0, &to, *marker != SIZE_MAX ? marker : NULL, work)
                     : status;
    }
    return status;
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
    status = litryn_edit_format_projection_scopes(r, projection, scopes, &work, &capability);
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
        status =
            litryn_edit_range_format_fragment_valid(r, fragment, p->start, p->end, &valid, &work);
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
    const size_t encoded_end = used; /* The typed text's bytes, the caret after them. */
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
            memcpy(payload + used, BLANKLINE, sizeof(BLANKLINE) - 1);
            used += sizeof(BLANKLINE) - 1;
        }
        const unsigned char *separator;
        size_t separator_length;
        litryn_edit_line_ending_bytes(ending, &separator, &separator_length);
        memcpy(payload + used, separator, separator_length);
        used += separator_length;
    }
    size_t written = used; /* The planner's own bytes, before any reopened header. */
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
        memcpy(payload + used, BLANKLINE, sizeof(BLANKLINE) - 1);
        used += sizeof(BLANKLINE) - 1;
    }
    if (breaking)
    {
        litryn_authored_plan_edit edits[3];
        size_t count = 0;
        if (prefix_ordinary)
        {
            edits[count++] = (litryn_authored_plan_edit){prefix_start, prefix_end - prefix_start,
                                                         SPACE, sizeof(SPACE) - 1};
        }
        const size_t own = count;
        edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
        if (suffix_ordinary)
        {
            edits[count++] = (litryn_authored_plan_edit){suffix_start, suffix_end - suffix_start,
                                                         SPACE, sizeof(SPACE) - 1};
        }
        status = end_atoms(r, edits, count, own, payload, written, &marker_offset, &work);
        used = edits[own].insert_length;
        if (status != LITRYN_OK)
        {
            goto done;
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
        status = litryn_edit_range_format_map_endpoint(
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
        litryn_authored_plan_edit edits[3];
        size_t count = 0;
        const bool shield_left = prefix_ordinary && !suffix;
        const bool shield_right = suffix_ordinary && (!prefix || prefix_ordinary);
        if (shield_left)
        {
            edits[count++] = (litryn_authored_plan_edit){prefix_start, prefix_end - prefix_start,
                                                         SPACE, sizeof(SPACE) - 1};
        }
        const size_t own = count;
        edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
        if (shield_right)
        {
            edits[count++] = (litryn_authored_plan_edit){suffix_start, suffix_end - suffix_start,
                                                         SPACE, sizeof(SPACE) - 1};
        }
        size_t no_marker = SIZE_MAX;
        status = end_atoms(r, edits, count, own, payload, 0, &no_marker, &work);
        if (status != LITRYN_OK)
        {
            goto done;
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
        status = litryn_edit_range_format_map_endpoint(
            edits, count, prefix ? prefix_end : suffix_start, false, &post);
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
    litryn_authored_plan_edit single = {start, end - start, payload, used};
    size_t typed_end = encoded_end, caret = encoded_end;
    status = litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length,
                                           &single, 1, 0, payload, 0, &typed_end, &caret, &work);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    used = single.insert_length;
    post = start + caret;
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

/* One retained edge, text or an atom of the paragraph's flow (a formula, code, a field, a note's
 * mark, an object in its line), expressed using the same canonical scope paths as the
 * one-Paragraph trimmer. No projected text is serialized into source. */
typedef struct splice_edge
{
    bool present, ordinary, space;
    size_t cut, unit_start, unit_end, depth;
    litryn_edit_format_scope *path;
} splice_edge;

/* The atom `atom` of a paragraph's flow stands in [*a, *b); *room is false for an object that takes
 * none in its line, free on its page or in a margin. */
static litryn_result splice_atom(const litryn_authored_paragraph_text_request *r,
                                 litryn_authored_handle atom, size_t *a, size_t *b, bool *room,
                                 litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    litryn_authored_origin whole;
    *room = true;
    litryn_result status = litryn_edit_node_whole(r->result, atom, &whole);
    status = status == LITRYN_OK ? litryn_authored_result_node(r->result, atom, &info) : status;
    work->authored_records_inspected += 2;
    if (status != LITRYN_OK)
    {
        return status;
    }
    *a = whole.start;
    *b = whole.start + whole.length;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_construct_info construct;
        status = litryn_authored_result_construct(r->result, atom, &construct);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && construct.complete &&
            construct.core_form == LITRYN_AUTHORED_CORE_ANCHORED)
        {
            const litryn_authored_text_edit_request read = {.source = r->source,
                                                            .syntax = r->syntax,
                                                            .result = r->result,
                                                            .source_id = r->source_id,
                                                            .expected_revision =
                                                                r->expected_revision,
                                                            .expected_length = r->expected_length};
            litryn_edit_anchor place = LITRYN_EDIT_IN_LINE;
            status = litryn_edit_anchor_placement(&read, atom, info.entry_count, &place, work);
            *room = place == LITRYN_EDIT_IN_LINE;
        }
    }
    return status;
}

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
        litryn_edit_format_projection_scopes(r, projection, scopes, work, capability);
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
        if (event.kind == LITRYN_AUTHORED_PROFILE_ATOM)
        {
            size_t from;
            size_t to;
            bool room;
            status = splice_atom(r, event.owner, &from, &to, &room, work);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (prefix ? to > position : from < position)
            {
                continue; /* Selected, or on the selection's other side. */
            }
            if (room && (prefix || !edge->present))
            {
                edge->present = true;
                edge->ordinary = edge->space = false;
                edge->unit_start = from;
                edge->unit_end = to;
                edge->cut = prefix ? to : from;
                context = event.context;
            }
            continue;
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
        status =
            litryn_edit_range_format_fragment_valid(r, fragment, p->start, p->end, &valid, work);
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

/* Whether a construct stands whole in [from, to) of `node`, a Paragraph or a scope of its text: an
 * object that takes no room in its line, which no edge names. */
static litryn_result splice_holds(const litryn_authored_result *result, litryn_authored_handle node,
                                  size_t from, size_t to, bool *held,
                                  litryn_authored_edit_measurement *work)
{
    litryn_authored_node_info info;
    size_t i = 0;
    litryn_result status = litryn_authored_result_node(result, node, &info);
    ++work->authored_records_inspected;
    if (from >= to || status != LITRYN_OK)
    {
        return status;
    }
    for (size_t e = 0; status == LITRYN_OK && !*held && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        status = litryn_authored_result_entry(result, node, e, &entry);
        ++work->authored_records_inspected;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            status = splice_holds(result, entry.target, from, to, held, work);
        }
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_child_before(result, node, info.child_count, from, &i, work);
    }
    /* The child before the first starting there may hold it. */
    for (i -= i != 0; status == LITRYN_OK && !*held && i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_origin whole;
        litryn_authored_node_info inner;
        status = litryn_edit_range_format_child(result, node, i, &child, &whole, work);
        status = status == LITRYN_OK ? litryn_authored_result_node(result, child, &inner) : status;
        if (status != LITRYN_OK || whole.start >= to)
        {
            break;
        }
        const bool construct = inner.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION;
        *held = construct && whole.start >= from && whole.length <= to - whole.start;
        if (!*held && (construct || inner.child_count) && whole.start + whole.length > from)
        {
            status = splice_holds(result, child, from, to, held, work);
        }
    }
    return status;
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
            status = litryn_edit_range_format_child(r->result, range->body, facts->first, &child,
                                                    &origin, work);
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
            status = litryn_edit_range_format_child(
                r->result, range->body, facts->first + facts->consumed - 1, &child, &origin, work);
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
    /* What the splice takes beside the selection is spaces and its scopes' own bytes. */
    bool held = false;
    for (size_t side = 0; status == LITRYN_OK && !held && side < 2 && range->count; ++side)
    {
        const format_paragraph *p = &range->paragraphs[side ? range->count - 1 : 0];
        status = splice_holds(r->result, p->owner, side ? p->end : facts->start,
                              side ? facts->end : p->start, &held, work);
    }
    if (held)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
    }
    return status;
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
        memcpy(payload + used, BLANKLINE, sizeof(BLANKLINE) - 1);
        used += sizeof(BLANKLINE) - 1;
    }
    const unsigned char *separator;
    size_t separator_length;
    litryn_edit_line_ending_bytes(ending, &separator, &separator_length);
    memcpy(payload + used, separator, separator_length);
    used += separator_length;
    const size_t written = used;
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
        memcpy(payload + used, BLANKLINE, sizeof(BLANKLINE) - 1);
        used += sizeof(BLANKLINE) - 1;
    }
    litryn_authored_plan_edit edits[3];
    size_t count = 0;
    if (left->ordinary)
    {
        edits[count++] = (litryn_authored_plan_edit){
            left->unit_start, left->unit_end - left->unit_start, SPACE, sizeof(SPACE) - 1};
    }
    const size_t main_edit = count;
    edits[count++] =
        (litryn_authored_plan_edit){facts.start, facts.end - facts.start, payload, used};
    if (right->ordinary)
    {
        edits[count++] = (litryn_authored_plan_edit){
            right->unit_start, right->unit_end - right->unit_start, SPACE, sizeof(SPACE) - 1};
    }
    status = end_atoms(r, edits, count, main_edit, payload, written, &marker_offset, &work);
    used = edits[main_edit].insert_length;
    if (status != LITRYN_OK)
    {
        goto done;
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
    status = litryn_edit_range_format_map_endpoint(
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
        memcpy(payload, BLANKLINE, sizeof(BLANKLINE) - 1);
        used = sizeof(BLANKLINE) - 1;
    }
    if (start == end && used == 0)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    litryn_authored_plan_edit edits[3];
    size_t count = 0;
    if (edges[0].ordinary && !edges[1].present)
    {
        edits[count++] = (litryn_authored_plan_edit){
            edges[0].unit_start, edges[0].unit_end - edges[0].unit_start, SPACE, sizeof(SPACE) - 1};
    }
    const size_t own = count;
    edits[count++] = (litryn_authored_plan_edit){start, end - start, payload, used};
    if (edges[1].ordinary && (!edges[0].present || edges[0].ordinary))
    {
        edits[count++] = (litryn_authored_plan_edit){
            edges[1].unit_start, edges[1].unit_end - edges[1].unit_start, SPACE, sizeof(SPACE) - 1};
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (i && edits[i - 1].start + edits[i - 1].delete_length > edits[i].start)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
            goto done;
        }
    }
    size_t no_marker = SIZE_MAX;
    status = end_atoms(r, edits, count, own, payload, blank ? used : 0, &no_marker, &work);
    used = edits[own].insert_length;
    if (status != LITRYN_OK)
    {
        goto done;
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
    status = litryn_edit_range_format_map_endpoint(edits, count, start, false, &post);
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
    const size_t typed_start = used;
    (void)litryn_edit_encode_literal(payload, &used, replacement, replacement_length,
                                     !left->present || left->space, !right->present || right->space,
                                     pipe);
    size_t payload_end = used;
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
    size_t typed_end = payload_end;
    status =
        litryn_edit_end_planned_atoms(r->source, r->expected_revision, r->expected_length, &edit, 1,
                                      0, payload, typed_start, &typed_end, &payload_end, &work);
    used = edit.insert_length;
    status = status == LITRYN_OK
                 ? litryn_edit_join_inline_check(r->source, r->syntax, &edit, 1, &work, &capability)
                 : status;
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
