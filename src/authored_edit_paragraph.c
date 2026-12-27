#include "authored_edit.h"
#include "authored_edit_context.h"
#include "authored_edit_private.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "edit_general.h"
#include "syntax_internal.h"
#include <string.h>

/* The join of two neighbouring paragraphs, and the empty paragraph beside one: the stages
 * litryn_authored_content_structure_plan_create plans DELETE_BACKWARD and DELETE_FORWARD through.
 */
typedef struct join_request
{
    const litryn_source *source;
    const litryn_syntax_tree *syntax;
    const litryn_authored_result *result;
    litryn_source_id source_id;
    litryn_u64 expected_revision;
    size_t expected_length;
    litryn_authored_handle left;
    litryn_authored_handle right;
    /* The Text at the seam on each side, for a paragraph whose \\block or \\quote holds several
     * paragraphs: the join takes the one at the seam. */
    litryn_authored_handle seam[2];
    bool forward; /* Delete at the left paragraph's end; else Backspace at the right's start. */
} join_request;

static litryn_result caret_retained(litryn_authored_text_edit_plan *plan, size_t caret,
                                    litryn_authored_edit_affinity affinity);

/* Whether only blank lines and comment lines (a trivia node holding a comment) stand between two
 * paragraphs of one body, and whether a comment is among them (`comments`). */
static bool syntax_paragraph_gap_supported(const litryn_syntax_tree *syntax, size_t owner,
                                           size_t left, size_t right, bool *comments,
                                           litryn_authored_edit_measurement *measurement)
{
    *comments = false;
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
            (record->as.node.kind != LITRYN_SYNTAX_BLANK_LINE &&
             record->as.node.kind != LITRYN_SYNTAX_TRIVIA) ||
            litryn_syntax_parent_entry(syntax, entry) != owner || record->as.node.entries == 0 ||
            record->as.node.entries > right - entry)
        {
            return false;
        }
        for (size_t i = entry + 1;
             record->as.node.kind == LITRYN_SYNTAX_TRIVIA && i < entry + record->as.node.entries;
             ++i)
        {
            const litryn_syntax_record *child = litryn_syntax_record_at(syntax, i);
            ++measurement->syntax_records_inspected;
            *comments = *comments || (child->type == LITRYN_SYNTAX_RECORD_NODE &&
                                      child->as.node.kind == LITRYN_SYNTAX_COMMENT);
        }
        entry += record->as.node.entries;
    }
    return entry == right;
}

/* One run of whitespace in a joined gap, [at, end) of `gap` (which starts at source `base`): its
 * line endings after the first go, so it ends one line, its indentation kept. False when it holds
 * anything else or no line ending. */
static bool comment_run(const unsigned char *gap, size_t base, size_t at, size_t end,
                        litryn_authored_plan_edit *edits, size_t *count)
{
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    for (size_t i = at; i < end; ++i)
    {
        const unsigned char b = gap[i];
        if (b != ' ' && b != '\t' && b != '\r' && b != '\n')
        {
            return false;
        }
        if (b == '\r' || b == '\n')
        {
            first =
                first == SIZE_MAX ? i + (b == '\r' && i + 1 < end && gap[i + 1] == '\n') : first;
            last = i;
        }
    }
    if (first == SIZE_MAX)
    {
        return false;
    }
    if (last > first)
    {
        edits[(*count)++] = (litryn_authored_plan_edit){base + first + 1, last - first, NULL, 0};
    }
    return true;
}

/* Two paragraphs with comment lines between them join as one paragraph keeping each comment on a
 * line of its own, where it was: a comment line in text is one inside a paragraph (LANGUAGE,
 * FRONTEND "Comments and Lua"), and the only spelling that keeps it. Only the blank lines go, each
 * run of line endings left one; the line endings around the comments read as one space between
 * the joined texts (EDITING "Comment lines in text"). The caret stays at the text it stood beside:
 * `caret`. */
static litryn_result comment_join_plan(litryn_allocator allocator, const join_request *request,
                                       size_t first, size_t last, const unsigned char *gap,
                                       size_t left_end, size_t right_start, size_t caret,
                                       litryn_authored_edit_measurement measurement,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    size_t comments = 0;
    for (size_t i = first; i < last; ++i)
    {
        const litryn_syntax_record *record = litryn_syntax_record_at(request->syntax, i);
        comments += record->type == LITRYN_SYNTAX_RECORD_NODE &&
                    record->as.node.kind == LITRYN_SYNTAX_COMMENT;
    }
    litryn_authored_plan_edit local[8];
    litryn_authored_plan_edit *edits = local;
    const size_t capacity = comments + 1;
    size_t bytes = 0;
    if (capacity > sizeof(local) / sizeof(*local))
    {
        if (capacity > SIZE_MAX / sizeof(*edits))
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        bytes = capacity * sizeof(*edits);
        const litryn_result status = litryn_edit_allocate_counted(
            allocator, bytes, _Alignof(litryn_authored_plan_edit), (void **)&edits, &measurement);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    size_t count = 0;
    size_t run = left_end;
    bool whole = true;
    for (size_t i = first; whole && i <= last; ++i)
    {
        const litryn_syntax_record *record =
            i < last ? litryn_syntax_record_at(request->syntax, i) : NULL;
        if (record && (record->type != LITRYN_SYNTAX_RECORD_NODE ||
                       record->as.node.kind != LITRYN_SYNTAX_COMMENT))
        {
            continue;
        }
        const size_t start = record ? litryn_edit_record_start(request->syntax, i) : right_start;
        whole = start >= run && start <= right_start &&
                comment_run(gap, left_end, run - left_end, start - left_end, edits, &count);
        run = record ? start + record->as.node.length : right_start;
    }
    litryn_result status = LITRYN_OK;
    if (!whole)
    {
        status =
            litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA, measurement,
                                    out_plan, out_disposition, out_capability, out_measurement);
    }
    else
    {
        size_t post = caret;
        for (size_t i = 0; i < count && edits[i].start < caret; ++i)
        {
            post -= edits[i].delete_length;
        }
        status = litryn_authored_plan_batch(
            allocator,
            (litryn_authored_plan_basis){request->source, request->source_id,
                                         request->expected_revision, request->expected_length},
            edits, count, left_end, right_start, post, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
            LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_SELECTION_TEXT,
            LITRYN_AUTHORED_SELECTION_TEXT, measurement, out_plan, out_disposition, out_capability,
            out_measurement);
    }
    if (bytes != 0)
    {
        litryn_deallocate(allocator, edits, bytes, _Alignof(litryn_authored_plan_edit));
    }
    return status;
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

static litryn_authored_text_edit_request text_request_for_join(const join_request *request,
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

/* Takes [start, end) out of the removals (each one's bytes outside it stay removed). */
static litryn_result join_keep(litryn_authored_plan_edit *edits, size_t *count, size_t capacity,
                               size_t start, size_t end)
{
    for (size_t i = 0; start < end && i < *count; ++i)
    {
        const litryn_authored_plan_edit edit = edits[i];
        const size_t edit_end = edit.start + edit.delete_length;
        if (edit_end <= start || edit.start >= end)
        {
            continue;
        }
        const bool before = edit.start < start;
        const bool after = edit_end > end;
        if (before && after)
        {
            if (*count == capacity)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            memmove(edits + i + 1, edits + i, (*count - i) * sizeof(*edits));
            ++*count;
            edits[i].delete_length = start - edit.start;
            edits[i + 1] = (litryn_authored_plan_edit){end, edit_end - end, NULL, 0};
            return LITRYN_OK;
        }
        if (before)
        {
            edits[i].delete_length = start - edit.start;
        }
        else if (after)
        {
            edits[i] = (litryn_authored_plan_edit){end, edit_end - end, NULL, 0};
        }
        else
        {
            memmove(edits + i, edits + i + 1, (*count - i - 1) * sizeof(*edits));
            --*count;
            --i;
        }
    }
    return LITRYN_OK;
}

/* The fixed scope of a paragraph's projection whose whole source ends (`end`) or starts at `at`,
 * directly inside context `parent`, or SIZE_MAX. */
static litryn_result join_scope_at(const litryn_authored_profile_projection *projection,
                                   size_t parent, size_t at, bool end, size_t *out,
                                   litryn_authored_profile_context *out_scope,
                                   litryn_authored_edit_measurement *work)
{
    *out = SIZE_MAX;
    const size_t count = litryn_authored_profile_projection_context_count(projection);
    for (size_t i = 1; i < count; ++i)
    {
        litryn_authored_profile_context scope;
        const litryn_result status =
            litryn_authored_profile_projection_context(projection, i, &scope);
        ++work->profile_contexts_inspected;
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (scope.parent != parent || !scope.has_whole_origin || !scope.has_open_origin ||
            !scope.has_close_origin || scope.whole_origin.source_entry)
        {
            continue;
        }
        const size_t edge =
            end ? scope.whole_origin.start + scope.whole_origin.length : scope.whole_origin.start;
        if (edge == at)
        {
            *out = i;
            *out_scope = scope;
            return LITRYN_OK;
        }
    }
    return LITRYN_OK;
}

/* Whether spans `a` and `b` (LANGUAGE §12: Enter splits one into two, its header copied) have
 * the same header bytes, each one the span planners admit (litryn_edit_span_scope_header). */
static litryn_result join_same_span(const join_request *r, litryn_authored_profile_context a,
                                    litryn_authored_profile_context b, bool *out,
                                    litryn_authored_edit_measurement *work)
{
    *out = false;
    const litryn_authored_paragraph_text_request request = {.source = r->source,
                                                            .syntax = r->syntax,
                                                            .result = r->result,
                                                            .source_id = r->source_id,
                                                            .expected_revision =
                                                                r->expected_revision,
                                                            .expected_length = r->expected_length};
    bool spans[2] = {false, false};
    size_t ends[2] = {0, 0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_result status =
        litryn_edit_span_scope_header(&request, a, &spans[0], &ends[0], NULL, work, &capability);
    if (status == LITRYN_OK && spans[0] && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        status = litryn_edit_span_scope_header(&request, b, &spans[1], &ends[1], NULL, work,
                                               &capability);
    }
    if (status != LITRYN_OK || !spans[0] || !spans[1] ||
        capability != LITRYN_AUTHORED_EDIT_CAPABLE ||
        ends[0] - a.whole_origin.start != ends[1] - b.whole_origin.start)
    {
        return status;
    }
    for (size_t k = 0; k < ends[0] - a.whole_origin.start; ++k)
    {
        unsigned char left;
        unsigned char right;
        status = litryn_edit_source_byte(r->source, r->expected_revision, a.whole_origin.start + k,
                                         &left, work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_source_byte(r->source, r->expected_revision,
                                             b.whole_origin.start + k, &right, work);
        }
        if (status != LITRYN_OK || left != right)
        {
            return status;
        }
    }
    *out = true;
    return LITRYN_OK;
}

/* Widens a join's removal [*start, *end) over the closing braces of the wrappers ending the left
 * paragraph and the headers of the wrappers of the same kinds starting the right one, outermost
 * first, while they pair: fixed scopes of one kind, or spans of the same header bytes. Every
 * context here is a fixed scope (its header canonical, its brace one byte) or a span, proved by
 * the caller. */
static litryn_result join_wrappers(const join_request *r,
                                   const litryn_authored_formatted_text sides[2], size_t *start,
                                   size_t *end, litryn_authored_edit_measurement *work)
{
    size_t left = sides[0].block.root_context;
    size_t right = sides[1].block.root_context;
    for (;;)
    {
        litryn_authored_profile_context a;
        litryn_authored_profile_context b;
        size_t i;
        size_t j;
        litryn_result status = join_scope_at(sides[0].projection, left, *start, true, &i, &a, work);
        if (status == LITRYN_OK && i != SIZE_MAX)
        {
            status = join_scope_at(sides[1].projection, right, *end, false, &j, &b, work);
        }
        bool same = false;
        if (status == LITRYN_OK && i != SIZE_MAX && j != SIZE_MAX &&
            a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE &&
            b.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE)
        {
            status = join_same_span(r, a, b, &same, work);
        }
        if (status != LITRYN_OK || i == SIZE_MAX || j == SIZE_MAX || a.kind != b.kind ||
            (a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_STYLE && !same) ||
            a.kind == LITRYN_AUTHORED_PROFILE_CONTEXT_PARAGRAPH)
        {
            return status;
        }
        *start = a.close_origin.start;
        *end = b.open_origin.start + b.open_origin.length;
        left = i;
        right = j;
    }
}

/* Where the paragraph's display starts, or ends: at its text, or at an object (an atom of its
 * windowed projection) beyond that, up to `limit`. */
static litryn_result join_edge(const join_request *r, const litryn_authored_formatted_text *side,
                               bool start, size_t limit, size_t *out,
                               litryn_authored_edit_measurement *work)
{
    *out = start ? side->visible_start : side->visible_end;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; status == LITRYN_OK && i < side->block.event_count; ++i)
    {
        litryn_authored_profile_event event;
        litryn_authored_origin whole;
        status = litryn_authored_profile_projection_event(side->projection,
                                                          side->block.first_event + i, &event);
        ++work->profile_events_inspected;
        if (status != LITRYN_OK || event.kind != LITRYN_AUTHORED_PROFILE_ATOM)
        {
            continue;
        }
        status = litryn_edit_node_whole(r->result, event.owner, &whole);
        ++work->authored_records_inspected;
        const size_t edge = start ? whole.start : whole.start + whole.length;
        if (status == LITRYN_OK && !whole.source_entry &&
            (start ? limit <= edge && edge < *out : *out < edge && edge <= limit))
        {
            *out = edge;
        }
    }
    return status;
}

/* Moves *start back, and *end on, over the spaces and line endings there. */
static litryn_result join_blanks(const join_request *r, size_t *start, size_t *end,
                                 litryn_authored_edit_measurement *work)
{
    litryn_result status = LITRYN_OK;
    for (size_t side = 0; side < 2; ++side)
    {
        while (status == LITRYN_OK && (side ? *end < r->expected_length : *start > 0))
        {
            unsigned char byte = 0;
            status = litryn_edit_source_byte(r->source, r->expected_revision,
                                             side ? *end : *start - 1, &byte, work);
            if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n')
            {
                break;
            }
            *start -= !side;
            *end += side;
        }
    }
    return status;
}

/* Suppressed exterior formatting is not a surviving logical separator. Remove
 * only its proved whitespace fragments, retaining every scope delimiter and atom.
 * Immediate source joins with ambiguous literal syntax conservatively refuse. */
static litryn_result visible_join_plan(litryn_allocator allocator, const join_request *r,
                                       const litryn_authored_formatted_text sides[2],
                                       size_t left_end, size_t right_start,
                                       litryn_authored_edit_measurement work,
                                       litryn_authored_text_edit_plan **out_plan,
                                       litryn_authored_edit_disposition *out_disposition,
                                       litryn_authored_edit_capability *out_capability,
                                       litryn_authored_edit_measurement *out_measurement)
{
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    size_t capacity = 5; /* The separator's removal, and the kept runs' splits. */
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
    /* The space Enter left beside the seam stays (`corner. ⏎⏎Yet` → `corner. Yet`); nothing is
     * added where there was none. */
    litryn_general_seam seam = {0};
    size_t text[2] = {left_end, right_start};
    status = join_edge(r, &sides[0], false, left_end, &text[0], &work);
    status =
        status == LITRYN_OK ? join_edge(r, &sides[1], true, right_start, &text[1], &work) : status;
    status = status == LITRYN_OK
                 ? litryn_general_edit_seam(r->source, r->expected_revision, r->syntax, text[0],
                                            text[1], r->forward, &seam)
                 : status;
    /* Wrappers of one kind closing the left paragraph and opening the right one join into one, as
     * Enter split them (LANGUAGE §12: neither holds a blank line): `\\strong{a}⏎⏎\\strong{b}`
     * joins as `\\strong{ab}`, outermost first, while the kinds pair; spans while their headers
     * are the same bytes. Two with a space of their own between, which stays, were two before. */
    size_t join_start = left_end;
    size_t join_end = right_start;
    status = status == LITRYN_OK ? join_blanks(r, &join_start, &join_end, &work) : status;
    const size_t trimmed = join_start;
    const bool two = text[0] < seam.keep && seam.keep < seam.kept && seam.kept < text[1];
    status = status == LITRYN_OK && !two ? join_wrappers(r, sides, &join_start, &join_end, &work)
                                         : status;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (join_start == trimmed)
    {
        join_start = left_end;
        join_end = right_start;
    }
    for (size_t side = 0; side < 2; ++side)
    {
        if (side == 1)
        {
            status = join_remove(edits, &count, join_start, join_end);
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
            bool span = false, link = false;
            size_t header_end = 0;
            status = litryn_authored_profile_projection_context(projection, i, &scope);
            /* A scope closing before the left paragraph's end or opening after the right one's
             * start is not at the seam, as a \\quote written in the same source paragraph as the
             * text it follows or precedes (no blank line between): the join leaves its bytes as
             * they are. */
            if (status == LITRYN_OK && scope.has_whole_origin &&
                (side ? scope.whole_origin.start > right_start
                      : scope.whole_origin.start + scope.whole_origin.length < left_end))
            {
                continue;
            }
            /* A \\link is admitted as a span is; it pairs with none (join_same_span), so links
             * at the seam stay apart. */
            if (status == LITRYN_OK)
            {
                status = litryn_edit_span_scope_header(&request, scope, &span, &header_end, &link,
                                                       &work, &capability);
            }
            if (status == LITRYN_OK && !span)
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
            if (a >= join_start && b <= join_end)
            {
                continue; /* Beside the wrappers, and gone with them. */
            }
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
            /* A scope holding nothing but spaces (`\nobreak{ }`) is written content: it stays. */
            if (event.context != 0)
            {
                litryn_authored_profile_context scope;
                bool only = false;
                status =
                    litryn_authored_profile_projection_context(projection, event.context, &scope);
                if (status == LITRYN_OK && scope.has_open_origin && scope.has_close_origin &&
                    !scope.open_origin.source_entry && !scope.close_origin.source_entry)
                {
                    status = litryn_edit_whitespace_source_range(
                        r->source, r->expected_revision,
                        scope.open_origin.start + scope.open_origin.length,
                        scope.close_origin.start, false, &only, &newline, &work);
                }
                if (status != LITRYN_OK)
                {
                    goto done;
                }
                if (only)
                {
                    continue;
                }
            }
            status = join_remove(edits, &count, a, b);
            if (status != LITRYN_OK)
            {
                goto done;
            }
        }
    }
    status = join_keep(edits, &count, capacity, seam.keep, seam.kept);
    if (status != LITRYN_OK)
    {
        goto done;
    }
    /* A bare name the joined text would continue (`\\page-number` then `Next`) is ended by
     * empty options, `()`, at its end (LANGUAGE §12 "Tokens"); the batch's command seams are then
     * proved here, its comment and delimiter seams as for any join. */
    bool terminated = false;
    for (size_t i = 0; i < count; ++i)
    {
        bool terminate = false;
        bool dot = false;
        status = litryn_edit_command_join(r->source, r->syntax, edits, count, i, &terminate, &dot,
                                          &work, &capability);
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
        if (terminate)
        {
            if (edits[i].insert_length)
            {
                capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
                goto done;
            }
            /* The name end, and the dot it goes before, which the edit then takes in. */
            static const unsigned char body[] = LITRYN_EDIT_NAME_END ".";
            edits[i].insert = body;
            edits[i].insert_length = sizeof(body) - 2 + dot;
            edits[i].start -= dot;
            edits[i].delete_length += dot;
            terminated = true;
        }
    }
    for (size_t i = 0; terminated && i < count; ++i)
    {
        bool shield = false;
        status = litryn_edit_comment_join(r->source, r->syntax, edits, count, i, &shield, NULL,
                                          &work, &capability);
        if (status == LITRYN_OK && shield)
        {
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY;
        }
        if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            goto done;
        }
    }
    status =
        terminated
            ? litryn_edit_join_delimiter_check(r->source, edits, count, &work, &capability)
            : litryn_edit_join_inline_check(r->source, r->syntax, edits, count, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }

    /* The caret's place through the actual staged transaction. A shield at or after it is not a
     * character inserted before the caret; the empty body a bare name's end gained here is. */
    const size_t old_post = seam.caret;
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
    for (size_t i = 0; terminated && i < count; ++i)
    {
        post += edits[i].start == old_post ? edits[i].insert_length : 0;
    }
    status = litryn_authored_plan_batch(
        allocator,
        (litryn_authored_plan_basis){r->source, r->source_id, r->expected_revision,
                                     r->expected_length},
        edits, count, edits[0].start, edits[count - 1].start + edits[count - 1].delete_length, post,
        0, seam.affinity, seam.affinity, LITRYN_AUTHORED_SELECTION_TEXT,
        LITRYN_AUTHORED_SELECTION_TEXT, work, out_plan, out_disposition, out_capability,
        out_measurement);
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

static litryn_result paragraph_join_plan(litryn_allocator allocator, const join_request *request,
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
    bool commented = false;
    size_t selected = 0;
    size_t left_end;
    size_t right_start;
    size_t gap_length = 0;
    litryn_result status;
    if (!litryn_allocator_is_valid(allocator) || request == NULL || content_scope == NULL ||
        sides == NULL || out_plan == NULL || out_disposition == NULL || out_capability == NULL)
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
    /* A windowed projection (Backspace and Delete window at the caret) admits each paragraph's
     * inline objects as atoms, kept whole beside the joined seam. */
    left_paragraph.atoms = right_paragraph.atoms = content_scope->windowed;
    if (left_paragraph.owner_entry != right_paragraph.owner_entry ||
        left_paragraph.syntax_entry >= right_paragraph.syntax_entry ||
        !syntax_paragraph_gap_supported(request->syntax, left_paragraph.owner_entry,
                                        left_paragraph.syntax_entry, right_paragraph.syntax_entry,
                                        &commented, &measurement))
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
    if (!commented && !whitespace_gap(gap, gap_length))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BOUNDARY_TRIVIA;
        goto done;
    }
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
    litryn_authored_paragraph_gap placement = {.body = body, .slot_count = info.child_count + 1};
    const litryn_authored_text_edit_request located =
        text_request_for_join(request, request->right);
    status =
        litryn_edit_position_slot(&located, &placement, right_paragraph.origin.start, &measurement);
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
    if (commented)
    {
        status = comment_join_plan(
            allocator, request,
            left_paragraph.syntax_entry +
                litryn_syntax_record_at(request->syntax, left_paragraph.syntax_entry)
                    ->as.node.entries,
            right_paragraph.syntax_entry, gap, left_end, right_start,
            request->forward ? left_end : sides[1].visible_start, measurement, out_plan,
            out_disposition, out_capability, out_measurement);
        goto done;
    }
    status = visible_join_plan(allocator, request, sides, left_end, right_start, measurement,
                               out_plan, out_disposition, out_capability, out_measurement);
done:
    if (gap != NULL)
    {
        litryn_deallocate(allocator, gap, gap_length, 1);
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

static litryn_result scoped_paragraph_join_stage(litryn_allocator allocator,
                                                 const join_request *request,
                                                 const litryn_authored_content_scope *content_scope,
                                                 litryn_authored_formatted_text out_sides[2],
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || request == NULL || out_sides == NULL ||
        out_plan == NULL || out_disposition == NULL || out_capability == NULL)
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
        if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE &&
            litryn_authored_handle_is_valid(request->seam[i]))
        {
            /* Several paragraphs in the source paragraph (a block's body beside its text): the
             * one at the seam. */
            litryn_authored_paragraph_text_request seam = r;
            seam.text = request->seam[i];
            capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_authored_profile_projection_destroy(sides[i].projection);
            sides[i] = (litryn_authored_formatted_text){0};
            status = litryn_edit_scoped_formatted_text_query(allocator, &seam, content_scope,
                                                             &sides[i], &capability, &acquired);
            if (status == LITRYN_OK)
            {
                status = litryn_edit_include_edit_measurement(&work, acquired);
            }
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
        if (event.kind == LITRYN_AUTHORED_PROFILE_ATOM)
        {
            /* An inline object or a field's label (a window's atom) stands on its side with its
             * own two stops. */
            litryn_authored_origin whole;
            status = litryn_edit_node_whole(r->result, event.owner, &whole);
            ++work->authored_records_inspected;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (whole.length && whole.start >= start && whole.start + whole.length <= end)
            {
                *out = true;
                return LITRYN_OK;
            }
            continue;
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

/* Backspace at the start of `paragraph`, child `selected` of the scope's Content of `count`, or
 * Delete at its end: an empty paragraph beside goes (its marker's correction, checked against
 * `retained` when given), or the paragraph beside joins it (*out_joined, `sides` the two
 * paragraphs' windowed projections, the caller's to destroy); with none beside, a no-op. */
static litryn_result
edge_join(litryn_allocator allocator, const litryn_authored_text_edit_request *r,
          litryn_authored_content_scope scope, litryn_authored_handle paragraph, size_t selected,
          size_t count, bool backward, const litryn_authored_correction_text *retained,
          litryn_authored_formatted_text sides[2], litryn_authored_correction_side correction[2],
          litryn_authored_text_edit_plan **plan, litryn_authored_edit_disposition *disposition,
          litryn_authored_edit_capability *capability, litryn_authored_edit_measurement *planned,
          bool *out_joined)
{
    *out_joined = false;
    *planned = (litryn_authored_edit_measurement){0};
    if (backward ? selected == 0 : selected + 1 >= count)
    {
        /* Nothing before the Content's first paragraph or after its last: the key changes
         * nothing, as in Word. */
        *disposition = LITRYN_AUTHORED_EDIT_NOOP;
        return LITRYN_OK;
    }
    litryn_authored_handle neighbor;
    litryn_result status = litryn_authored_result_child(
        r->result, scope.content, backward ? selected - 1 : selected + 1, &neighbor);
    ++planned->authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_node_info neighbor_info;
    status = litryn_authored_result_node(r->result, neighbor, &neighbor_info);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (neighbor_info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        litryn_authored_text_edit_request deletion = *r;
        deletion.target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE;
        deletion.target = neighbor;
        deletion.replacement = NULL;
        litryn_authored_origin marker;
        litryn_authored_edit_measurement queried = {0};
        status = litryn_authored_content_blankline_query(allocator, &deletion, scope, &marker,
                                                         capability, &queried);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(planned, queried);
        }
        if (status != LITRYN_OK || *capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return status;
        }
        deletion.selection = (litryn_authored_edit_selection){
            marker.start, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT};
        litryn_authored_edit_measurement corrected = {0};
        status = litryn_authored_paragraph_correction_stage(
            allocator, &deletion,
            backward ? LITRYN_AUTHORED_CORRECTION_BACKWARD : LITRYN_AUTHORED_CORRECTION_FORWARD,
            retained, correction, plan, disposition, capability, &corrected);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_include_edit_measurement(planned, corrected);
        }
        return status;
    }
    litryn_authored_handle far = litryn_authored_handle_null();
    status = litryn_edit_seam_text(r->result, neighbor, backward, &far, planned);
    if (status != LITRYN_OK)
    {
        return status;
    }
    const join_request join = {.source = r->source,
                               .syntax = r->syntax,
                               .result = r->result,
                               .source_id = r->source_id,
                               .expected_revision = r->expected_revision,
                               .expected_length = r->expected_length,
                               .left = backward ? neighbor : paragraph,
                               .right = backward ? paragraph : neighbor,
                               .seam = {backward ? far : r->target, backward ? r->target : far},
                               .forward = !backward};
    litryn_authored_edit_measurement joined = {0};
    status = scoped_paragraph_join_stage(allocator, &join, &scope, sides, plan, disposition,
                                         capability, &joined);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(planned, joined);
    }
    *out_joined = true;
    return status;
}

/* Every finalized edit, and the planner's complete shielding footprint, lies within the Content's
 * interior; else the plan is refused as BODY. */
static litryn_result plan_within(const litryn_authored_text_edit_plan *plan, size_t interior_start,
                                 size_t interior_end, litryn_authored_edit_capability *capability)
{
    size_t start;
    size_t length;
    litryn_result status = litryn_authored_text_edit_plan_footprint(plan, &start, &length);
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (start < interior_start || start > interior_end || length > interior_end - start)
    {
        *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
    }
    for (size_t i = 0; i < litryn_authored_text_edit_plan_edit_count(plan); ++i)
    {
        litryn_source_edit edit;
        status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (edit.start < interior_start || edit.start > interior_end ||
            edit.delete_length > interior_end - edit.start)
        {
            *capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        }
    }
    return LITRYN_OK;
}

static bool work_within(const litryn_authored_edit_measurement *work,
                        litryn_authored_content_scope scope)
{
    return work->authored_records_inspected <= scope.records &&
           work->syntax_records_inspected <= scope.records &&
           work->profile_contexts_inspected <= scope.records &&
           work->profile_events_inspected <= scope.records &&
           work->text_fragments_inspected <= scope.records &&
           work->context_bytes_inspected <= scope.bytes;
}

/* The plan's caret: `caret` mapped past the plan's edits (after an insertion there), in text. */
static litryn_result caret_retained(litryn_authored_text_edit_plan *plan, size_t caret,
                                    litryn_authored_edit_affinity affinity)
{
    size_t mapped;
    const litryn_result status = litryn_authored_plan_map_retained(plan, caret, &mapped);
    if (status != LITRYN_OK)
    {
        return status;
    }
    litryn_authored_edit_post_selection *post =
        &litryn_authored_plan_draft_get(plan)->post_selection;
    post->kind = LITRYN_AUTHORED_EDIT_POST_TEXT;
    post->start = mapped;
    post->length = 0;
    post->start_affinity = post->end_affinity = affinity;
    post->roles[0] = post->roles[1] = LITRYN_AUTHORED_SELECTION_TEXT;
    return LITRYN_OK;
}

litryn_result litryn_authored_anchored_join_plan(litryn_allocator allocator,
                                                 const litryn_authored_text_edit_request *input,
                                                 litryn_authored_content_scope scope,
                                                 bool *out_applies,
                                                 litryn_authored_text_edit_plan **out_plan,
                                                 litryn_authored_edit_disposition *out_disposition,
                                                 litryn_authored_edit_capability *out_capability,
                                                 litryn_authored_edit_measurement *out_measurement)
{
    if (!litryn_allocator_is_valid(allocator) || !input || !out_applies || !out_plan ||
        !out_disposition || !out_capability || !scope.records || !scope.bytes)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_edit_measurement planned = {0};
    litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_formatted_text sides[2] = {0};
    litryn_authored_correction_side correction[2] = {0};
    size_t position = 0;
    litryn_authored_text_edit_request scoped = *input;
    scoped.content_scope = &scope;
    const litryn_authored_text_edit_request *r = &scoped;
    litryn_result status = litryn_authored_anchored_edge(r, scope, out_applies, &position, &work);
    if (status != LITRYN_OK || !*out_applies)
    {
        return status;
    }
    litryn_authored_origin object;
    status = litryn_edit_node_whole(r->result, r->target, &object);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool backward = r->selection.start == object.start;
    /* As Backspace and Delete at a Text's edge: structure a separator parts from the caret is an
     * opaque neighbour, and the object one atom of its paragraph's flow. */
    scope.windowed = true;
    scope.window_start = scope.window_end = r->selection.start;
    size_t interior_start = 0;
    size_t interior_end = 0;
    status =
        litryn_edit_content_interior(r, scope, &interior_start, &interior_end, &work, &capability);
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        goto done;
    }
    /* The paragraph the object starts or ends: the scope's child starting or ending there. */
    litryn_authored_node_info content;
    status = litryn_authored_result_node(r->result, scope.content, &content);
    ++work.authored_records_inspected;
    litryn_authored_handle paragraph = litryn_authored_handle_null();
    litryn_authored_origin origin = {0};
    size_t selected = 0;
    if (status == LITRYN_OK && (backward || position))
    {
        status = litryn_edit_range_flow_child(r->result, scope.content, position - !backward,
                                              &paragraph, &selected, &work);
    }
    const bool stands = status == LITRYN_OK && litryn_authored_handle_is_valid(paragraph);
    status = stands ? litryn_edit_node_whole(r->result, paragraph, &origin) : status;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!stands || (backward ? origin.start : origin.start + origin.length) != position)
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_PARAGRAPH;
        goto done;
    }
    bool joined = false;
    status =
        edge_join(allocator, r, scope, paragraph, selected, content.child_count, backward, NULL,
                  sides, correction, &plan, &disposition, &capability, &planned, &joined);
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    for (size_t i = 0; joined && i < 2; ++i)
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
    status = plan_within(plan, interior_start, interior_end, &capability);
    if (status == LITRYN_OK && capability == LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        /* The caret stays at the object's edge: before it, or after it (and after the empty
         * options `()` a join inserted there to end its name). */
        status = caret_retained(plan, object.start,
                                backward ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
        for (size_t i = 0; status == LITRYN_OK && joined && !backward &&
                           i < litryn_authored_text_edit_plan_edit_count(plan);
             ++i)
        {
            litryn_source_edit edit;
            status = litryn_authored_text_edit_plan_edit(plan, i, &edit);
            if (status == LITRYN_OK && edit.start == object.start + object.length)
            {
                litryn_authored_plan_draft_get(plan)->post_selection.start += edit.insert_length;
            }
        }
        if (status == LITRYN_OK && !backward)
        {
            litryn_authored_plan_draft_get(plan)->post_selection.start += object.length;
        }
    }
done:
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
        litryn_authored_profile_projection_destroy(correction[i].projection);
    }
    if (status == LITRYN_OK && !work_within(&work, scope))
    {
        status = LITRYN_ERROR_LIMIT;
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        litryn_authored_text_edit_plan_destroy(plan);
        if (status != LITRYN_OK)
        {
            *out_plan = NULL;
            return status;
        }
        return litryn_edit_unsupported(capability, work, out_plan, out_disposition, out_capability,
                                       out_measurement);
    }
    if (plan)
    {
        litryn_authored_plan_draft_get(plan)->measurement = work;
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
        /* Structure a separator parts from the caret is an opaque neighbour (EDITING "Presentation
         * flow"). */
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
        r->selection.length ||
        (action != LITRYN_AUTHORED_CONTENT_REPLACE && r->replacement_length) ||
        action < LITRYN_AUTHORED_CONTENT_DELETE_BACKWARD ||
        action > LITRYN_AUTHORED_CONTENT_REPLACE || r->line_ending < LITRYN_AUTHORED_EDIT_LINE_LF ||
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
        if (!litryn_authored_handle_equal(r->target, scope.content))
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
        if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
        {
            status = litryn_authored_paragraph_position_plan_create(
                allocator, r, &plan, &disposition, &capability, &planned);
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
        if (action == LITRYN_AUTHORED_CONTENT_REPLACE)
        {
            status = litryn_authored_paragraph_position_plan_create(
                allocator, r, &plan, &disposition, &capability, &planned);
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
    litryn_authored_handle paragraph;
    litryn_authored_origin origin = {0};
    size_t selected = 0;
    status = litryn_edit_range_flow_child(r->result, scope.content, text.paragraph_start,
                                          &paragraph, &selected, &work);
    const bool stands = status == LITRYN_OK && litryn_authored_handle_is_valid(paragraph);
    status = stands ? litryn_edit_node_whole(r->result, paragraph, &origin) : status;
    if (status != LITRYN_OK)
    {
        goto done;
    }
    if (!stands || origin.start != text.paragraph_start)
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
    if (r->selection.start != (backward ? formatted.visible_start : formatted.visible_end))
    {
        capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        goto done;
    }
    const litryn_authored_correction_text retained = {paragraph, r->target, r->selection.start};
    bool joined = false;
    status =
        edge_join(allocator, r, scope, paragraph, selected, info.child_count, backward, &retained,
                  sides, correction, &plan, &disposition, &capability, &planned, &joined);
    if (status == LITRYN_OK && !joined && disposition == LITRYN_AUTHORED_EDIT_NOOP)
    {
        /* A no-op only at the Content's own edge, nothing but whitespace between: a
         * paragraph a \block holds is not its Content's first or last. */
        bool white = false, newline = false;
        status = litryn_edit_whitespace_source_range(
            r->source, r->expected_revision, backward ? interior_start : formatted.visible_end,
            backward ? formatted.visible_start : interior_end, true, &white, &newline, &work);
        if (status == LITRYN_OK && !white)
        {
            disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
        }
    }
    if (status == LITRYN_OK && !joined)
    {
        /* An empty paragraph beside went (its correction keeps its own sides), or the key
         * changes nothing. */
        status = litryn_edit_include_edit_measurement(&work, planned);
        goto finalize;
    }
    if (status == LITRYN_OK)
    {
        status = litryn_edit_include_edit_measurement(&work, planned);
    }
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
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
finalize:
    if (status != LITRYN_OK || capability != LITRYN_AUTHORED_EDIT_CAPABLE || !plan)
    {
        goto done;
    }
    status = plan_within(plan, interior_start, interior_end, &capability);
done:
    litryn_edit_destroy_text_context(allocator, &text);
    litryn_authored_profile_projection_destroy(formatted.projection);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_authored_profile_projection_destroy(sides[i].projection);
        litryn_authored_profile_projection_destroy(correction[i].projection);
    }
    if (status == LITRYN_OK && !work_within(&work, scope))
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
