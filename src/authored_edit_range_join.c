/* Joins across a range: headings, lists, items and paragraphs joined to what follows, and blocks
 * joined. */
#include "authored_edit.h"
#include "authored_edit_format.h"
#include "authored_edit_private.h"
#include "authored_edit_range_internal.h"
#include "authored_edit_text.h"
#include "authored_plan_build.h"
#include "edit_general.h"
#include <string.h>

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
            status = litryn_edit_range_break_interior(r, scope, w->handles[i], s, ok, work);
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
    litryn_authored_handle owner = flow;
    litryn_authored_handle child;
    litryn_result status = LITRYN_OK;
    for (int level = 0; status == LITRYN_OK && level < 2; ++level)
    {
        size_t index;
        status = litryn_edit_range_flow_child(r->result, owner, at, &child, &index, work);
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
        return litryn_edit_range_break_interior(r, scope, child, out, found, work);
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
        return litryn_edit_range_join_body(result, w->handles[level - 1], out, work);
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
        case LITRYN_AUTHORED_CORE_TODAY:
        case LITRYN_AUTHORED_CORE_FOOTNOTE:
        case LITRYN_AUTHORED_CORE_ENDNOTE:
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
    litryn_result status = litryn_edit_range_flow_child(r->result, flow, at, &child, &index, work);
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
    litryn_authored_handle owner = flow;
    size_t first = index;
    size_t last = index;
    size_t count = 0;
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
        status = litryn_edit_range_format_child(r->result, owner, c, &child, &whole, work);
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

static litryn_result block_seam_space(const litryn_authored_text_edit_request *r, size_t from,
                                      size_t to, unsigned char *out,
                                      litryn_authored_edit_measurement *work);

/* Whether `first`'s text ends or `second`'s, if any, starts on a line of its own, whose line ending
 * the two joined would show between them: the general edit joins those. A comment's line ending
 * after the first stays where the second starts at its opener: it goes on below the comment. */
static litryn_result join_lines(const litryn_authored_text_edit_request *r, const break_step *first,
                                const break_step *second, bool *lines,
                                litryn_authored_edit_measurement *work)
{
    size_t text = second ? second->interior_start : 0;
    size_t closer = 0;
    size_t unused = 0;
    litryn_result status = litryn_edit_range_own_lines(r, first, &unused, &closer, work);
    status = status == LITRYN_OK && second
                 ? litryn_edit_range_own_lines(r, second, &text, &unused, work)
                 : status;
    size_t noted = 0;
    status = status == LITRYN_OK && closer != first->interior_end
                 ? litryn_general_edit_note_ending(r->source, r->expected_revision, r->syntax, NULL,
                                                   closer, &noted)
                 : status;
    *lines =
        (second && text != second->interior_start) || (!noted && closer != first->interior_end);
    return status;
}

/* Backspace at the start of a heading's text (EDITING "Enter in a heading or a list item"), as
 * Word joins a paragraph to the one before, the earlier one's kind kept: after a heading, the two
 * join, the first's options kept (the inverse of Enter's split); after an ordinary paragraph, the
 * heading's text joins it and the heading goes, with the line endings that set text after it
 * apart; at the start of its text the key changes nothing. After an empty paragraph, or anything
 * else, *out_applies stays false for the other planners. */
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
    /* What stands before the heading, past the spaces between, in the heading's flow. */
    const size_t up = c && w->path[c - 1].kind == LITRYN_AUTHORED_PARAGRAPH ? c - 1 : c;
    litryn_authored_handle flow = litryn_authored_handle_null();
    status = join_flow(r->result, w, up, scope, &flow, &work);
    /* Objects standing free before it take no room. */
    size_t end = heading.whole.start;
    status = status == LITRYN_OK
                 ? litryn_authored_free_before(r, flow, heading.whole.start, false, &end, &work)
                 : status;
    const bool past = end < heading.whole.start;
    for (; status == LITRYN_OK && end > 0; --end)
    {
        unsigned char byte;
        status = flow_byte(r, end - 1, &byte, &work);
        if (status != LITRYN_OK || !flow_space(byte))
        {
            break;
        }
    }
    /* Text written before it in its own source paragraph is the paragraph before: ordinary
     * text, it joins (else the other planners decide). */
    bool shared = false, paragraph = false;
    if (status == LITRYN_OK && end > 0 && !past)
    {
        const litryn_authored_handle owner = w->owners[c];
        litryn_authored_handle child = litryn_authored_handle_null();
        size_t index = 0;
        status = litryn_edit_range_flow_child(r->result, owner, end - 1, &child, &index, &work);
        shared =
            status == LITRYN_OK && litryn_authored_handle_is_valid(child) && index < w->index[c];
        paragraph = shared;
        for (size_t i = w->index[c]; status == LITRYN_OK && paragraph && i-- > 0;)
        {
            litryn_authored_node_info info;
            status = litryn_authored_result_child(r->result, owner, i, &child);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_node(r->result, child, &info);
                ++work.authored_records_inspected;
            }
            if (status != LITRYN_OK || info.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR)
            {
                /* A separator between: the heading starts its own paragraph after all. */
                shared = paragraph = i < index;
                break;
            }
            if (i <= index)
            {
                status = join_inline(r->result, child, &paragraph, &work);
            }
        }
        if (status == LITRYN_OK && shared && !paragraph)
        {
            return status;
        }
    }
    litryn_authored_handle prior = litryn_authored_handle_null();
    if (status == LITRYN_OK && end > 0 && !shared)
    {
        size_t index = 0;
        status = litryn_edit_range_flow_child(r->result, flow, end - 1, &prior, &index, &work);
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    if (past && litryn_authored_handle_is_valid(prior))
    {
        return LITRYN_OK; /* Text before the objects joins past them (join_past_free). */
    }
    if (!shared && !litryn_authored_handle_is_valid(prior))
    {
        /* The heading starts its text: nothing is before it, as in Word. Within a block, the
         * block's own join decides. */
        if (up)
        {
            return LITRYN_OK;
        }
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
    /* An empty paragraph before: it goes, and the heading stays, as Word removes the empty
     * paragraph Enter at the heading's start left (the marker's own planner). */
    if (!shared)
    {
        litryn_authored_handle other = prior;
        litryn_authored_node_info info = {0};
        status = litryn_authored_result_node(r->result, other, &info);
        ++work.authored_records_inspected;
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
    /* A heading before: the two join, the first's options kept. */
    break_step before = {0};
    bool found = false;
    if (status == LITRYN_OK && !shared)
    {
        status = join_sibling(r, scope, flow, SIZE_MAX, end, LITRYN_AUTHORED_CORE_HEADING, &before,
                              NULL, &found, &work);
    }
    /* Else an ordinary paragraph before: the heading's text joins it. */
    size_t run_start = 0;
    size_t run_end = 0;
    if (status == LITRYN_OK && !found && !shared)
    {
        status = join_run(r, flow, end - 1, &run_start, &run_end, &paragraph, &work);
    }
    bool lines = false;
    status =
        status == LITRYN_OK && found ? join_lines(r, &before, &heading, &lines, &work) : status;
    if (status != LITRYN_OK || (!found && !paragraph))
    {
        return status;
    }
    if (lines)
    {
        *out_applies = true;
        return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY, work,
                                       out_plan, out_disposition, out_capability, out_measurement);
    }
    const size_t heading_end = heading.whole.start + heading.whole.length;
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0;
    size_t post = 0;
    unsigned char kept = 0;
    unsigned char tail[2 * 2];
    if (found)
    {
        edits[edit_count++] = (litryn_authored_plan_edit){
            before.interior_end, heading.interior_start - before.interior_end, NULL, 0};
        post = at - edits[0].delete_length;
    }
    else
    {
        /* One space or tab written at the seam stays; the heading's closing gives way to the
         * line endings that keep text written after it a paragraph of its own. */
        size_t lead = 0;
        size_t trail = 0;
        status = block_seam_space(r, end, heading.whole.start, &kept, &work);
        if (status == LITRYN_OK)
        {
            status = litryn_edit_range_heading_separation(r, heading.whole.start, heading_end,
                                                          &lead, &trail, &work);
        }
        if (status != LITRYN_OK)
        {
            return status;
        }
        const unsigned char *separator;
        size_t width;
        litryn_edit_single_line_ending_bytes(ending, &separator, &width);
        for (size_t i = 0; i < trail && i < 2; ++i)
        {
            memcpy(tail + i * width, separator, width);
        }
        edits[edit_count++] =
            (litryn_authored_plan_edit){end, heading.interior_start - end, &kept, kept ? 1u : 0u};
        edits[edit_count++] =
            (litryn_authored_plan_edit){heading.interior_end, heading_end - heading.interior_end,
                                        tail, (trail < 2 ? trail : 2) * width};
        post = at - edits[0].delete_length + edits[0].insert_length;
    }
    *out_applies = true;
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

/* Whether an empty paragraph's marker (`\\blankline`, alone or in a Paragraph of its own) of
 * `flow` starts at `at`: *end is its end, else 0. */
static litryn_result flow_marker(const litryn_authored_text_edit_request *r,
                                 litryn_authored_handle flow, size_t at, size_t *end,
                                 litryn_authored_edit_measurement *work)
{
    *end = 0;
    litryn_authored_handle child = litryn_authored_handle_null();
    size_t index = 0;
    litryn_result status = litryn_edit_range_flow_child(r->result, flow, at, &child, &index, work);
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
        unsigned char byte;
        unsigned char next = 0;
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
        status = litryn_edit_range_join_body(r->result, call, &items, &work);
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
    size_t body = run_start;
    size_t end = run_end;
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
    unsigned char mine[BREAK_HEADER];
    unsigned char theirs[BREAK_HEADER];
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
        if (closing > (size_t)2 * BREAK_HEADER)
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
    const break_step *box = &w->path[w->container];
    const break_step *outer = &w->path[w->list];
    const size_t box_end = box->whole.start + box->whole.length;
    const size_t list_end = outer->whole.start + outer->whole.length;
    *out_applies = true;
    bool ok = true;
    for (size_t i = 0; i < w->list; ++i)
    {
        ok = ok && w->path[i].core != LITRYN_AUTHORED_CORE_ITEM;
    }
    litryn_authored_handle body = litryn_authored_handle_null();
    litryn_result status =
        litryn_edit_range_join_body(r->result, w->handles[w->container], &body, &work);
    litryn_authored_node_info info = {0};
    if (status == LITRYN_OK && litryn_authored_handle_is_valid(body))
    {
        status = litryn_authored_result_node(r->result, body, &info);
        ++work.authored_records_inspected;
    }
    /* A separator at its body's edge is its braces' own lines'. */
    for (size_t c = 0, held = 0, parted = 0; status == LITRYN_OK && ok && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        litryn_authored_node_info part;
        status = litryn_authored_result_child(r->result, body, c, &child);
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_node(r->result, child, &part);
            ++work.authored_records_inspected;
        }
        const bool separator =
            status == LITRYN_OK && part.kind == LITRYN_AUTHORED_PARAGRAPH_SEPARATOR;
        ok = status == LITRYN_OK && (separator || !parted);
        parted += separator && held;
        held += !separator;
    }
    size_t text_start = box->interior_start;
    size_t text_end = box->interior_end;
    status = status == LITRYN_OK && ok
                 ? litryn_edit_range_own_lines(r, box, &text_start, &text_end, &work)
                 : status;
    /* The spaces before and after the item, back to its siblings or the list's braces. */
    size_t gap_start = box->whole.start;
    size_t next_start = box_end;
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
    const bool first = gap_start == outer->interior_start;
    const bool last = next_start == outer->interior_end;
    size_t opening = 0, closing_start = 0; /* The list's copied header and closing. */
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_list_split(r, outer, &opening, &closing_start, &work);
    }
    bool header = true, closing = true;
    if (status == LITRYN_OK && !last)
    {
        status = litryn_edit_range_break_header(r, outer->whole.start, outer->interior_start,
                                                &header, &work);
    }
    if (status == LITRYN_OK && !first)
    {
        status = litryn_edit_range_break_header(r, outer->interior_end, list_end, &closing, &work);
    }
    size_t indent_start = outer->whole.start;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_break_indent(r, outer->whole.start, &indent_start, &work);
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
    unsigned char before[3 * BREAK_HEADER + 8];
    unsigned char after[3 * BREAK_HEADER + 8];
    size_t before_length = 0;
    size_t after_length = 0;
    if (!first)
    {
        /* The list closes before the text, which starts a line of its own after a blank one. */
        const size_t n = list_end - closing_start;
        status = litryn_source_copy(r->source, r->expected_revision, closing_start, n, before);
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
        const size_t n = opening - outer->whole.start;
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
         text_start - (first ? outer->whole.start : gap_start), before, before_length},
        {text_end, (last ? list_end : next_start) - text_end, after, after_length}};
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
    size_t before = marker.start;
    size_t after = end;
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
    unsigned char mine[BREAK_HEADER];
    unsigned char theirs[BREAK_HEADER];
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
    size_t last = lists[0].interior_end;
    size_t first = lists[1].interior_start;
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
        status = litryn_edit_range_join_body(r->result, calls[1], &items, &work);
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
        status = litryn_edit_range_join_body(r->result, calls[0], &earlier, &work);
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
        size_t lead_length = first - lists[1].interior_start;
        size_t lines = 0;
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
    size_t run_start = 0;
    size_t run_end = 0;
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
    size_t opening = block.interior_start, closing = 0;
    if (list)
    {
        litryn_authored_handle items = litryn_authored_handle_null();
        status = litryn_edit_range_join_body(r->result, call, &items, &work);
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
        status = litryn_edit_range_list_split(r, &block, &opening, &closing, &work);
        if (status != LITRYN_OK)
        {
            return status;
        }
    }
    /* The item's or heading's text must be one paragraph of text. */
    bool blank = false;
    status = flow_blank(r, item.interior_start, item.interior_end, &blank, &work);
    size_t lead = 0;
    size_t trail = 0;
    if (status == LITRYN_OK)
    {
        status = litryn_edit_range_heading_separation(r, block.whole.start, block_end, &lead,
                                                      &trail, &work);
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
    unsigned char tail[2 * 2 + 2 * BREAK_HEADER];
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
        const size_t n = opening - block.whole.start;
        status = litryn_source_copy(r->source, r->expected_revision, block.whole.start, n,
                                    tail + tail_length);
        tail_length += n;
        work.source_bytes_copied += n;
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

/* item_paragraph, the caret at `at` of the item's text, past the objects that stand before that. */
static litryn_result item_leaves(litryn_allocator allocator,
                                 const litryn_authored_text_edit_request *r,
                                 litryn_authored_content_scope scope,
                                 litryn_authored_edit_line_ending ending, const break_walk_path *w,
                                 size_t at, litryn_authored_edit_measurement work,
                                 bool *out_applies, litryn_authored_text_edit_plan **out_plan,
                                 litryn_authored_edit_disposition *out_disposition,
                                 litryn_authored_edit_capability *out_capability,
                                 litryn_authored_edit_measurement *out_measurement)
{
    const break_step *const box = &w->path[w->container];
    size_t text = box->interior_start;
    size_t closer = box->interior_end;
    litryn_result status = litryn_edit_range_own_lines(r, box, &text, &closer, &work);
    status = status == LITRYN_OK
                 ? item_paragraph(allocator, r, scope, ending, w, work, out_applies, out_plan,
                                  out_disposition, out_capability, out_measurement)
                 : status;
    if (status == LITRYN_OK && *out_applies && *out_plan && at > text)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.start += at - text;
    }
    return status;
}

/* Backspace on an empty paragraph that stands alone in an item, or after the objects standing free
 * in it: the item leaves its list with them, as an empty item ends the list. */
static litryn_result empty_item(litryn_allocator allocator,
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
    litryn_authored_origin marker;
    break_walk_path w;
    litryn_result status = litryn_edit_node_whole(r->result, r->target, &marker);
    ++work.authored_records_inspected;
    if (status != LITRYN_OK || marker.source_entry || r->selection.length)
    {
        return status;
    }
    status = litryn_edit_range_break_walk(r, scope, marker.start, false, &w, &work);
    if (status != LITRYN_OK || !w.found || w.container == SIZE_MAX || w.list == SIZE_MAX ||
        w.list > w.container || w.path[w.container].core != LITRYN_AUTHORED_CORE_ITEM)
    {
        return status;
    }
    for (size_t i = 0; i < w.list; ++i)
    {
        if (w.path[i].core == LITRYN_AUTHORED_CORE_ITEM)
        {
            return LITRYN_OK;
        }
    }
    const break_step *box = &w.path[w.container];
    litryn_authored_handle body = litryn_authored_handle_null();
    size_t start = box->interior_start;
    bool alone = false;
    status = litryn_edit_range_join_body(r->result, w.handles[w.container], &body, &work);
    status = status == LITRYN_OK && litryn_authored_handle_is_valid(body)
                 ? litryn_authored_free_run(r, body, marker.start, &start, &work)
                 : status;
    status = status == LITRYN_OK ? flow_blank(r, start, marker.start, &alone, &work) : status;
    status = status == LITRYN_OK && alone
                 ? flow_blank(r, marker.start + marker.length, box->interior_end, &alone, &work)
                 : status;
    status = status == LITRYN_OK && alone
                 ? item_leaves(allocator, r, scope, ending, &w, marker.start, work, out_applies,
                               out_plan, out_disposition, out_capability, out_measurement)
                 : status;
    if (status == LITRYN_OK && *out_applies && *out_plan)
    {
        litryn_authored_plan_draft_get(*out_plan)->post_selection.kind =
            LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    return status;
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
        const litryn_result status =
            forward ? LITRYN_OK
                    : empty_item(allocator, r, scope, ending, out_applies, out_plan,
                                 out_disposition, out_capability, out_measurement);
        return status != LITRYN_OK || *out_applies
                   ? status
                   : marker_list_merge(allocator, r, scope, ending, forward, out_applies, out_plan,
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
    status = litryn_edit_range_break_walk(r, scope, gap ? at : a.start, gap, &w, &work);
    if (status != LITRYN_OK || !w.found)
    {
        return status;
    }
    /* What joins: an item to the item after it (Delete), the paragraph after a list to its last
     * item, or the ordinary paragraph after a heading to the heading. Backspace at an item's start
     * makes it a paragraph, and on an empty item ends the list there. */
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0;
    size_t post = 0;
    size_t closer_start = 0;
    size_t closer_length = 0;
    litryn_authored_edit_affinity affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    bool ok = false;
    const bool item = w.container != SIZE_MAX &&
                      w.path[w.container].core == LITRYN_AUTHORED_CORE_ITEM && w.list != SIZE_MAX &&
                      w.list < w.container;
    if (item)
    {
        const break_step *box = &w.path[w.container];
        const break_step *outer = &w.path[w.list];
        const size_t box_end = box->whole.start + box->whole.length;
        if (gap && !forward)
        {
            return LITRYN_OK; /* An empty item ends its list there, as Enter in it does. */
        }
        bool nested = false;
        for (size_t i = 0; i < w.list; ++i)
        {
            nested = nested || w.path[i].core == LITRYN_AUTHORED_CORE_ITEM;
        }
        if (!forward)
        {
            /* Past the objects standing free before its text, which take no room. */
            litryn_authored_handle body = litryn_authored_handle_null();
            size_t start = box->interior_start;
            status = litryn_edit_range_join_body(r->result, w.handles[w.container], &body, &work);
            status = status == LITRYN_OK && litryn_authored_handle_is_valid(body)
                         ? litryn_authored_free_run(r, body, at, &start, &work)
                         : status;
            status = status == LITRYN_OK
                         ? join_edge(r, scope, &w, w.container + 1, start, at, true, &ok, &work)
                         : status;
            if (status != LITRYN_OK || !ok || (nested && start != box->interior_start))
            {
                return status;
            }
            if (!nested)
            {
                return item_leaves(allocator, r, scope, ending, &w, at, work, out_applies, out_plan,
                                   out_disposition, out_capability, out_measurement);
            }
        }
        litryn_authored_handle items;
        status = litryn_edit_range_join_body(r->result, w.handles[w.list], &items, &work);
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
            bool lines = false;
            status =
                status == LITRYN_OK && found ? join_lines(r, &sibling, box, &lines, &work) : status;
            if (status != LITRYN_OK || !found)
            {
                return status;
            }
            if (lines)
            {
                *out_applies = true;
                return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                               work, out_plan, out_disposition, out_capability,
                                               out_measurement);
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
            size_t run_start = 0;
            size_t run_end = 0;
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
        bool lines = false;
        status = status == LITRYN_OK && found && !gap ? join_lines(r, box, &sibling, &lines, &work)
                                                      : status;
        if (status != LITRYN_OK || !found)
        {
            return status;
        }
        if (lines)
        {
            *out_applies = true;
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                           work, out_plan, out_disposition, out_capability,
                                           out_measurement);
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
        size_t run_start = 0;
        size_t run_end = 0;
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
            bool lines = false;
            status = found ? join_lines(r, &heading, &following, &lines, &work) : status;
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (lines)
            {
                *out_applies = true;
                return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                               work, out_plan, out_disposition, out_capability,
                                               out_measurement);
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
        bool lines = false;
        status = found ? join_lines(r, &heading, NULL, &lines, &work) : status;
        if (status != LITRYN_OK || !found)
        {
            return status;
        }
        if (lines)
        {
            *out_applies = true;
            return litryn_edit_unsupported(LITRYN_AUTHORED_EDIT_UNSUPPORTED_STRUCTURED_BOUNDARY,
                                           work, out_plan, out_disposition, out_capability,
                                           out_measurement);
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
    return litryn_edit_range_break_interior(r, scope, call, out, ok, work);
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
    litryn_result status = litryn_edit_range_join_body(r->result, call, &body, work);
    if (status != LITRYN_OK || !litryn_authored_handle_is_valid(body))
    {
        return status;
    }
    litryn_authored_node_info info;
    status = litryn_authored_result_node(r->result, body, &info);
    ++work->authored_records_inspected;
    if (status != LITRYN_OK || !info.child_count)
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
    if (status != LITRYN_OK)
    {
        return status;
    }
    *out = whole.start + whole.length;
    for (size_t c = index; status == LITRYN_OK && c < info.child_count; ++c)
    {
        litryn_authored_handle child;
        bool fits = false;
        litryn_authored_origin held;
        status = litryn_edit_range_format_child(r->result, paragraph, c, &child, &held, work);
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
    status = litryn_edit_range_break_walk(r, scope, a.start, false, &w, &work);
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
    litryn_authored_handle call = litryn_authored_handle_null();
    litryn_authored_handle text = litryn_authored_handle_null();
    block_place text_at = {0};
    block_place block_at = top;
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
            status = litryn_edit_range_flow_child(r->result, w.handles[0], a.start, &child, &index,
                                                  &work);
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
    size_t p_start = 0;
    size_t p_end = 0;
    size_t other = SIZE_MAX;
    bool marker = false;
    status = block_edge_paragraph(r, &block, call, before, &p_start, &p_end, &marker, &other, &ok,
                                  &work);
    if (status != LITRYN_OK || !ok)
    {
        return status;
    }
    const size_t block_end = block.whole.start + block.whole.length;
    litryn_authored_plan_edit edits[2];
    size_t edit_count = 0;
    size_t post = 0;
    unsigned char kept = 0;
    unsigned char closer[BREAK_HEADER];
    unsigned char header[BREAK_HEADER];
    unsigned char lines[4];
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
