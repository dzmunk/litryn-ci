#include "edit_general.h"
#include "live_session_internal.h"
#include "live_session_text_formats.h"
#include "source_form.h"
#include <string.h>

litryn_result litryn_live_first_text(litryn_live_session *s, bool story, litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     unsigned char **buffer, size_t *size)
{
    *buffer = NULL;
    *size = 0;
    size_t lead = 0;
    size_t place = edit->start;
    bool own = false;
    litryn_result r = edit->insert_length
                          ? litryn_general_edit_vacant(s->source, s->state.revision, s->syntax,
                                                       edit->start, story, &place, &own)
                          : LITRYN_OK;
    if (r != LITRYN_OK || !own)
    {
        return r;
    }
    const unsigned char *const text = edit->insert;
    size_t length = edit->insert_length;
    while (length && (text[length - 1] == '\n' || text[length - 1] == '\r') &&
           post->start < edit->start + length)
    {
        --length; /* The line ending it goes before is the line's own. */
    }
    litryn_vector bytes;
    r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK ? litryn_form_line(s->source, s->state.revision, s->allocator, place, place,
                                          false, (const char *)text, length, &bytes, &lead)
                       : r;
    r = r == LITRYN_OK ? litryn_allocate(s->allocator, bytes.length, 1, (void **)buffer) : r;
    if (r == LITRYN_OK)
    {
        memcpy(*buffer, bytes.data, bytes.length);
        *size = bytes.length;
        post->start = post->start - edit->start + place + lead;
        /* What it replaced, the spaces and line endings of the body, stays. */
        *edit = (litryn_source_edit){.start = place, .insert = *buffer, .insert_length = *size};
    }
    litryn_vector_destroy(&bytes);
    return r;
}

/* The space without a stop of its own, as a line ending beside a call on a line of its own shows
 * and one written on both sides of a command's brace: its source *space, first of what shows in the
 * evaluated text [from, until) between two stops of a paragraph from the key's side; no length
 * where that is anything else, *other, a line break alone, *breaks. A call that needs its line
 * keeps the space, and one that shows nothing within it is what the key reaches. */
static litryn_result space_between(litryn_live_session *s, const native_selection *proved,
                                   size_t from, size_t until, bool forward,
                                   litryn_authored_edit_selection *space, bool *other, bool *breaks)
{
    const size_t caret = proved->source.start;
    litryn_live_text_walk walk = litryn_live_text_walk_start(&proved->view, from, until, !forward);
    litryn_text_mapping m;
    bool shows = false;
    *other = *breaks = false;
    while (!shows && litryn_live_text_walk_any(&walk, &m))
    {
        shows = m.logical_length != 0;
    }
    if (!shows)
    {
        return LITRYN_OK;
    }
    const litryn_text_item item =
        litryn_evaluated_item_at(&proved->view, &walk.items, forward ? walk.item - 1 : walk.item);
    *other = item.kind != LITRYN_TEXT_ITEM_ORDINARY_SPACE ||
             item.suppression != LITRYN_TEXT_SUPPRESSION_NONE;
    *breaks = item.kind == LITRYN_TEXT_ITEM_HARD_BREAK && item.logical_length == until - from;
    litryn_text_cursor mappings = {0};
    size_t start = 0;
    size_t end = 0;
    for (size_t k = 0; !*other && k < item.mapping_count; ++k)
    {
        m = litryn_text_mapping_at(&proved->view.records, &mappings, item.first_mapping + k);
        *other = m.origin.source_entry || (m.owner.domain != LITRYN_FLOW_AUTHORED &&
                                           m.owner.domain != LITRYN_FLOW_SOURCE_TRIVIA);
        start = k ? start : m.origin.start;
        end = m.origin.start + m.origin.length;
    }
    if (*other)
    {
        return LITRYN_OK;
    }
    bool lined[2] = {false, false};
    litryn_general_reach reach;
    litryn_result r =
        litryn_general_edit_reach(s->source, s->state.revision, s->syntax, caret, forward, &reach);
    *other =
        r == LITRYN_OK && (reach.kind == LITRYN_GENERAL_REACH_APART ||
                           (reach.start < reach.end && start <= reach.start && reach.end <= end));
    for (size_t side = 0; r == LITRYN_OK && side < 2; ++side)
    {
        r = litryn_live_call_lined(s, &proved->view,
                                   item.logical_start + (side ? item.logical_length : 0), side != 0,
                                   start, end, &lined[side]);
    }
    *other = *other || lined[0] || lined[1];
    if (r == LITRYN_OK && !*other)
    {
        space->start = start;
        space->length = end - start;
    }
    return r;
}

/* Whether the stop `at` is one of the caret's paragraph, `proved`, a text or an object there; or
 * with the caret at what stands in it on lines of its own, as displayed maths does, *past, of the
 * text the source goes on with. */
static litryn_result stop_in_paragraph(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved,
                                       const litryn_native_edit_stop *at, bool *out, bool *past)
{
    const litryn_forward_targets *const targets = &proved->owner->edits;
    const size_t target = at->target - proved->index_target;
    *out = *past = false;
    if (at->target < proved->index_target || target >= litryn_forward_target_count(targets))
    {
        return LITRYN_OK;
    }
    const litryn_forward_target_kind kind = litryn_forward_target_at(targets, NULL, target).kind;
    const litryn_forward_target own = litryn_forward_target_at(targets, NULL, proved->target);
    const size_t paragraph = litryn_live_selection_paragraph(proved, proved->target);
    /* None for an object that is all of its paragraph. */
    if (paragraph != SIZE_MAX && litryn_live_selection_paragraph(proved, target) == paragraph)
    {
        *out = kind == LITRYN_FORWARD_TARGET_TEXT || kind == LITRYN_FORWARD_TARGET_OBJECT;
        return LITRYN_OK;
    }
    if (kind != LITRYN_FORWARD_TARGET_TEXT || own.kind != LITRYN_FORWARD_TARGET_OBJECT)
    {
        return LITRYN_OK;
    }
    /* From the call itself: the caret behind one on a line of its own stands past that line. */
    native_selection there;
    litryn_authored_origin object;
    id.target = at->target;
    id.anchor = id.focus = at->id;
    litryn_result r = litryn_live_selection_get(s, id, &there);
    r = r == LITRYN_OK ? litryn_edit_node_whole(document_authored(s), own.owner, &object) : r;
    r = r == LITRYN_OK && !object.source_entry
            ? litryn_general_edit_same_paragraph(s->source, s->state.revision, s->syntax,
                                                 object.start, there.source.start, out)
            : r;
    *past = *out;
    return r;
}

/* The range `whole`, `cell`, of what a key reaches past the caret `id`, begun at that caret, whose
 * text the place stays in, where no object that takes no room stands between. */
static litryn_result from_caret(litryn_live_session *s, litryn_live_edit_target id, bool forward,
                                litryn_live_edit_target *whole, native_selection *cell)
{
    native_selection ranged;
    litryn_vector free;
    const size_t end = cell->source.start + cell->source.length;
    id.focus = whole->focus;
    litryn_result r = litryn_live_selection_get(s, id, &ranged);
    if (r != LITRYN_OK)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    const size_t from = forward ? ranged.source.start : end;
    const size_t to = forward ? cell->source.start : ranged.source.start + ranged.source.length;
    r = litryn_vector_init(&free, s->allocator, sizeof(litryn_authored_origin),
                           _Alignof(litryn_authored_origin));
    r = r == LITRYN_OK && from < to
            ? litryn_general_edit_free_within(s->source, s->state.revision, s->syntax, from, to,
                                              true, &free)
            : r;
    if (r == LITRYN_OK && !free.length)
    {
        *whole = id;
        *cell = ranged;
    }
    litryn_vector_destroy(&free);
    return r;
}

/* Whether one call stands between the stops `near` and `next`: what it shows has no place for the
 * caret, as an unknown command's name and the words one writes, and goes whole. */
static litryn_result call_between(litryn_live_session *s, litryn_live_edit_target id,
                                  const litryn_native_edit_stop *near,
                                  const litryn_native_edit_stop *next, bool *out)
{
    native_selection ranged;
    id.target = near->target;
    id.anchor = near->id;
    id.focus = next->id;
    *out = false;
    const litryn_result r = litryn_live_selection_get(s, id, &ranged);
    if (r != LITRYN_OK || !ranged.source.length)
    {
        return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r;
    }
    const size_t from = ranged.source.start;
    return litryn_general_edit_one_call(s->source, s->state.revision, s->syntax, from,
                                        from + ranged.source.length, out);
}

litryn_result litryn_live_key_reached(litryn_live_session *s, litryn_live_edit_target *id,
                                      bool forward, native_selection *proved, bool *found)
{
    litryn_live_stops stops;
    litryn_native_edit_stop next;
    bool stands = true;
    bool parted = false; /* From the text by what displayed maths hides beside it, which stays. */
    *found = false;
    litryn_result r = litryn_live_stops_at(s, *id, &stops);
    for (litryn_native_edit_stop near = stops.caret; r == LITRYN_OK && stands; near = next)
    {
        r = litryn_live_stop_beside(&stops, &near, forward ? 1 : -1, &next, &stands);
        if (r != LITRYN_OK || !stands)
        {
            break;
        }
        /* From one side of a cell, or of a grapheme's joined ones, to the other. */
        bool cell = near.after != next.after && next.after == forward;
        if (!cell)
        {
            bool past = false;
            r = stop_in_paragraph(s, *id, proved, &next, &stands, &past);
            parted = parted || past;
            if (r == LITRYN_OK && stands && !past)
            {
                /* Where the two stand in the evaluated text of their story. */
                const size_t a = proved->logical + (near.logical - stops.caret.logical);
                const size_t b = proved->logical + (next.logical - stops.caret.logical);
                litryn_authored_edit_selection space = proved->source;
                bool other = false;
                r = a != b ? space_between(s, proved, forward ? a : b, forward ? b : a, forward,
                                           &space, &other, &cell)
                           : r;
                r = r == LITRYN_OK && other && !cell ? call_between(s, *id, &near, &next, &cell)
                                                     : r;
                stands = (!other || cell) && !space.length;
                proved->source = space;
            }
        }
        if (r == LITRYN_OK && cell)
        {
            litryn_live_edit_target whole = *id;
            native_selection ranged;
            whole.target = near.target;
            whole.anchor = near.id;
            whole.focus = next.id;
            r = litryn_live_selection_get(s, whole, &ranged);
            if (r == LITRYN_ERROR_INVALID_ARGUMENT)
            {
                r = LITRYN_OK; /* A line break beside an empty line alone, which no range holds. */
                break;
            }
            if (r == LITRYN_OK && ranged.source.length && !parted)
            {
                r = from_caret(s, *id, forward, &whole, &ranged);
            }
            if (r == LITRYN_OK && ranged.source.length)
            {
                *id = whole;
                *proved = ranged;
                *found = true;
                break;
            }
        }
    }
    return r;
}

litryn_result litryn_live_joins_lined(litryn_live_session *s, const native_selection *proved,
                                      bool forward, size_t at, bool *out)
{
    *out = false;
    const size_t own = litryn_live_selection_paragraph(proved, proved->target);
    if (own >= proved->view.paragraph_count)
    {
        return LITRYN_OK;
    }
    const litryn_text_paragraph p = litryn_text_paragraph_get(&proved->view.records, own);
    const size_t caret = proved->source.start;
    return litryn_live_call_lined(s, &proved->view,
                                  p.logical_start + (forward ? p.logical_length : 0), forward,
                                  forward ? caret : at, forward ? at : caret, out);
}

/* A run of identical structural keys is offered with a single current caret. The first
 * key goes through the normal planner. Extend its edit only while the result of the next
 * key is proved on that same publication. All remaining keys await a fresh caret. */

/* A bare marker owned directly by the story. Equal logical offsets do not distinguish
 * adjacent empty paragraphs, so check both its admitted target and its authored node. */
static bool bare(const native_selection *selection, size_t position)
{
    const litryn_forward_targets *targets = &selection->owner->edits;
    const litryn_forward_target x = litryn_forward_target_at(targets, NULL, selection->target);
    const litryn_visual_authority *authorities = targets->authorities.data;
    const litryn_authored_result *a = targets->story_authored;
    if (!a || x.kind != LITRYN_FORWARD_TARGET_BLANKLINE || x.scoped ||
        x.authority >= targets->authorities.length ||
        authorities[x.authority].kind != LITRYN_VISUAL_DIRECT_STORY ||
        x.marker_origin.source_entry || x.marker_origin.length != sizeof("\\blankline") - 1 ||
        x.marker_origin.start != position || selection->source.start != position ||
        selection->source.length)
    {
        return false;
    }
    litryn_authored_edit_measurement work = {0};
    litryn_authored_handle child;
    size_t index;
    return litryn_edit_flow_child(a, targets->story_content, position, &child, &index, &work) ==
               LITRYN_OK &&
           litryn_authored_handle_equal(child, x.owner);
}

/* Whether the bytes are what one more Enter at an empty paragraph writes: two line endings, its
 * line's spaces and a bare marker. */
static bool marker_unit(const unsigned char *bytes, size_t length, const char *ending)
{
    static const char marker[] = "\\blankline";
    const size_t width = sizeof(marker) - 1;
    const size_t by = strlen(ending);
    size_t at = 2 * by;
    if (length < at + width || memcmp(bytes, ending, by) || memcmp(bytes + by, ending, by) ||
        memcmp(bytes + length - width, marker, width))
    {
        return false;
    }
    while (bytes[at] == ' ' || bytes[at] == '\t')
    {
        ++at;
    }
    return at + width == length;
}

litryn_result litryn_live_marker_inputs(litryn_live_session *s, litryn_live_edit_target id,
                                        const native_selection *selection, litryn_source_edit *edit,
                                        litryn_authored_edit_post_selection *post)
{
    litryn_live_input_steps *steps = s->inputs;
    if (!steps || steps->offer->ends)
    {
        return LITRYN_OK;
    }
    const unsigned extra = steps->offer->extra;
    const litryn_live_edit_action action = steps->offer->action;
    static const char *const endings[] = {"\n", "\r\n", "\r"};
    const char *const ending = endings[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
    const size_t width = sizeof("\\blankline") - 1;
    const size_t position = selection->source.start;
    const litryn_forward_targets *targets = &selection->owner->edits;
    litryn_authored_origin body;
    bool last = false;
    if (post->kind != LITRYN_AUTHORED_EDIT_POST_BLANKLINE || !bare(selection, position) ||
        litryn_edit_node_whole(targets->story_authored, targets->story_content, &body) !=
            LITRYN_OK ||
        body.source_entry || !body.length || body.start + body.length - 1 < position + width ||
        litryn_live_blank_source(s, position + width, body.start + body.length - 1, &last) !=
            LITRYN_OK ||
        !last)
    {
        return LITRYN_OK;
    }
    /* At the end of its text, whose closing brace may stand on a line of its own, each Enter
     * appends exactly this separator and marker. Each Backspace removes one such unit, leaving the
     * marker before it in place. Keep the last marker for its own key, which restores the empty
     * body. */
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && !edit->delete_length &&
        edit->start == position + width && marker_unit(edit->insert, edit->insert_length, ending) &&
        post->start == position + edit->insert_length)
    {
        steps->start = edit->start;
        steps->result.inset = width;
        for (unsigned i = 0; i <= extra; ++i)
        {
            const litryn_result r =
                litryn_live_insert_step(steps, edit->insert, edit->insert_length);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
        edit->insert = steps->spelling.data;
        edit->insert_length = steps->spelling.length;
        post->start = edit->start + edit->insert_length - width;
        return LITRYN_OK;
    }
    unsigned char unit[64]; /* Of a line further in, each Backspace is a key of its own. */
    const size_t stride = edit->delete_length;
    if (action == LITRYN_LIVE_EDIT_DELETE_BACKWARD && !edit->insert_length && stride &&
        stride <= sizeof(unit) && edit->start + stride == position + width &&
        post->start + stride == position &&
        litryn_source_copy(s->source, id.revision, edit->start, stride, unit) == LITRYN_OK &&
        marker_unit(unit, stride, ending))
    {
        native_selection previous;
        for (unsigned i = 0; i <= extra; ++i)
        {
            if (i && edit->start < stride)
            {
                break;
            }
            const size_t at = i ? edit->start - stride : edit->start;
            unsigned char before[sizeof(unit)];
            if (at < width ||
                litryn_source_copy(s->source, id.revision, at, stride, before) != LITRYN_OK ||
                memcmp(before, unit, stride) || !litryn_live_previous_stop(s, &id, &previous) ||
                previous.owner != selection->owner || !bare(&previous, at - width))
            {
                break;
            }
            if (i)
            {
                edit->start = at;
                edit->delete_length += stride;
                post->start = at - width;
                post->start_affinity = previous.source.start_affinity;
                post->end_affinity = previous.source.end_affinity;
                steps->start = edit->start;
                steps->erased = edit->delete_length;
                steps->result.extra = i;
            }
        }
    }
    return LITRYN_OK;
}

const litryn_source *litryn_live_source(const litryn_live_session *s)
{
    return s ? s->source : NULL;
}

void litryn_live_source_adopt(litryn_live_session *s, const litryn_source_text *text)
{
    litryn_source_text_adopt(s->source, text);
}
