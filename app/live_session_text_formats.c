/* The formats of selected text (EDITING "Formatting"): the text a selection reaches is found, its
 * words and the commands round them are read from the source, and one property of them is changed
 * as edit_format.h changes it, in one transaction. */
#include "live_session_text_formats.h"
#include "live_session_opened.h"

#include <string.h>

#define TRY(call) \
    do \
    { \
        const litryn_result tried = (call); \
        if (tried != LITRYN_OK) \
        { \
            return tried; \
        } \
    } while (0)

#define NONE LITRYN_FORMAT_NONE

typedef litryn_live_text_place text_place;

/* Where the text stands --------------------------------------------------------------------- */

litryn_result litryn_live_text_ready(const litryn_live_session *s,
                                     litryn_live_format_selection selected)
{
    if (!s->policy.editable || !s->policy.native || !s->state.derived)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(association(s, selected.target.epoch, selected.target.revision));
    return s->good.info.publication && s->good.info.revision == s->state.revision
               ? LITRYN_OK
               : LITRYN_ERROR_REVISION_MISMATCH;
}

bool litryn_live_targets_within(const litryn_forward_targets *t, size_t from, size_t until,
                                size_t ends[2])
{
    litryn_forward_cursor near = {0};
    for (size_t side = 0; side < 2; ++side)
    {
        /* The targets that end at or before `from`, then those that start before `until`. */
        size_t low = 0;
        size_t high = litryn_forward_target_count(t);
        while (low < high)
        {
            const size_t mid = low + (high - low) / 2;
            const litryn_forward_interval at = litryn_forward_interval_at(t, &near, mid);
            const bool before =
                side ? at.logical_start < until : at.logical_start + at.logical_length <= from;
            low = before ? mid + 1 : low;
            high = before ? high : mid;
        }
        ends[side] = low;
    }
    /* The lines of empty paragraphs at its ends, and gaps there, hold no text of it. */
    while (ends[0] < ends[1] && litryn_live_caret_alone(t, &near, ends[0]))
    {
        ++ends[0];
    }
    while (ends[0] < ends[1] && litryn_live_caret_alone(t, &near, ends[1] - 1))
    {
        --ends[1];
    }
    const bool any = ends[0] < ends[1];
    ends[1] -= any;
    return any;
}

/* The Content the targets `ends` stand in, in the source being edited, the selection cut to it;
 * *found false where they stand in none together. */
static litryn_result content_get(litryn_live_session *s, text_place *p, const size_t ends[2],
                                 bool *found)
{
    const litryn_authored_result *const authored = document_authored(s);
    const litryn_forward_targets *const targets = &p->owner->edits;
    litryn_forward_range_authority authority;
    litryn_result r =
        litryn_forward_range_authority_get(targets, litryn_render_frame_semantics(p->owner->frame),
                                           s->source, authored, ends[0], ends[1], &authority);
    if (r == LITRYN_OK)
    {
        p->content = authority.content;
    }
    else if (r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        /* One end in what a call was given and one outside it: the story holds both. A note's own
         * body, shown apart from the text round its mark, is no part of that. */
        if (litryn_forward_target_at(targets, NULL, ends[0]).scoped ||
            litryn_forward_target_at(targets, NULL, ends[1]).scoped ||
            !litryn_authored_handle_is_valid(targets->story_content))
        {
            return LITRYN_OK;
        }
        p->content = targets->story_content;
    }
    else
    {
        return r;
    }
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, p->content, &info));
    for (size_t i = 0; i < info.origin_count && !*found; ++i)
    {
        litryn_authored_origin body;
        TRY(litryn_authored_result_origin(authored, p->content, i, &body));
        if (body.role == LITRYN_AUTHORED_ORIGIN_BODY && !body.source_entry)
        {
            const size_t end = body.start + body.length;
            p->start = p->start > body.start ? p->start : body.start;
            p->end = p->end < end ? p->end : end;
            *found = p->start < p->end;
        }
    }
    return LITRYN_OK;
}

/* Whether the selected text starts, or `last` ends, with words that no target holds: those a
 * command writes itself, or source with a problem. */
static bool words_unheld(const text_place *p, bool last)
{
    litryn_live_text_walk walk =
        litryn_live_text_walk_start(&p->view, p->logical_start, p->logical_end, last);
    litryn_text_mapping m;
    return litryn_live_text_walk_any(&walk, &m) &&
           litryn_forward_mapping_target(&p->owner->edits, NULL, walk.mapping) == SIZE_MAX;
}

/* The side of the words the end of the selection `id` stands on, its `last`, and the place of their
 * own stop there: that end, or where it is on the text beside them the stop at the same place of
 * the shown text on their side. */
static litryn_result own_stop(litryn_live_session *s, litryn_live_edit_target id,
                              const native_selection *proof, bool last, text_place *p)
{
    litryn_live_stops stops;
    litryn_native_edit_stop ends[2];
    TRY(litryn_live_stops_of(proof, &stops));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id.anchor, &ends[0]));
    TRY(litryn_native_edit_stop_get(stops.index, stops.view.identity, id.focus, &ends[1]));
    const size_t at = (litryn_native_edit_stop_order(&ends[0], &ends[1]) < 0) == last;
    native_selection own = *proof;
    bool on_side = ends[at].after == last;
    if (last && !on_side)
    {
        /* An empty line after a hard break has only its start stop. It is also the end
         * of the selected line, inside any block the format writes round it. */
        litryn_native_edit_cell cell;
        TRY(litryn_native_edit_read_cell(stops.index, ends[at].id / 2, &cell));
        on_side = cell.kind == LITRYN_NATIVE_EDIT_HARDLINE;
    }
    if (on_side)
    {
        p->ends[last].stands = LITRYN_FORMAT_AT_PLACE;
    }
    else
    {
        litryn_native_edit_stop stop;
        bool found;
        TRY(litryn_live_stop_beside(&stops, &ends[at], last ? -1 : 1, &stop, &found));
        if (!found || stop.after != last || stop.logical != ends[at].logical)
        {
            return LITRYN_OK;
        }
        id.target = at ? id.target : stop.target;
        *(at ? &id.focus : &id.anchor) = stop.id;
        const litryn_result r = litryn_live_selection_get(s, id, &own);
        if (r != LITRYN_OK)
        {
            return r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_OK : r; /* Another text's. */
        }
    }
    p->own[last] = own.source.start + (last ? own.source.length : 0);
    return LITRYN_OK;
}

static litryn_result place_visual(litryn_live_session *s, litryn_live_edit_target target,
                                  text_place *p, bool *found)
{
    native_selection proof;
    TRY(litryn_live_selection_get(s, target, &proof));
    const litryn_forward_targets *const targets = &proof.owner->edits;
    p->owner = proof.owner;
    p->view = proof.view;
    p->start = proof.source.start;
    p->end = proof.source.start + proof.source.length;
    p->logical_start = proof.logical;
    p->logical_end = proof.logical + proof.logical_length;
    const size_t stands[2] = {proof.first_target, proof.last_target};
    size_t ends[2];
    if (!proof.source.length)
    {
        return LITRYN_OK;
    }
    if (!litryn_live_targets_within(targets, p->logical_start, p->logical_end, ends))
    {
        ends[0] = stands[0];
        ends[1] = stands[1];
    }
    for (size_t side = 0; side < 2; ++side)
    {
        const bool beside =
            words_unheld(p, side) || litryn_live_selection_paragraph(&proof, stands[side]) !=
                                         litryn_live_selection_paragraph(&proof, ends[side]);
        p->ends[side] =
            (litryn_format_end){.stands = LITRYN_FORMAT_BESIDE, .at = side ? p->end : p->start};
        p->own[side] = NONE;
        p->kinds[side] = beside ? litryn_live_target_post_kind(targets, stands[side])
                                : LITRYN_AUTHORED_EDIT_POST_TEXT;
        TRY(beside ? LITRYN_OK : own_stop(s, target, &proof, side, p));
    }
    p->target = ends[0];
    return content_get(s, p, ends, found);
}

/* The first and the last target of a story whose text the source's [start, end) reaches, those in
 * notes only where it reaches no other, into `ends`, which hold SIZE_MAX and keep it where none
 * does. Mark the ends of the range the text itself covers. */
static litryn_result source_targets(const litryn_live_session *s,
                                    const litryn_native_presentation *owner, size_t start,
                                    size_t end, size_t ends[2], bool covered[2])
{
    const litryn_forward_targets *const targets = &owner->edits;
    litryn_evaluated_snapshot view;
    TRY(litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view));
    litryn_text_cursor placed = {0};
    litryn_typography_cursor contexts = {0};
    bool notes = false; /* `ends` are in notes. */
    litryn_forward_cursor hint = {0};
    for (size_t i = 0; i < litryn_forward_target_count(targets); ++i)
    {
        const litryn_forward_target t = litryn_forward_target_at(targets, &hint, i);
        litryn_authored_origin origin;
        if (t.kind != LITRYN_FORWARD_TARGET_TEXT)
        {
            continue;
        }
        TRY(litryn_edit_node_whole(document_authored(s), t.owner, &origin));
        /* Text of another file of the book is not in this source's selection. */
        if (origin.source_entry || origin.start >= end || origin.start + origin.length <= start)
        {
            continue;
        }
        covered[0] |= origin.start <= start;
        covered[1] |= end <= origin.start + origin.length;
        const bool noted = litryn_live_paragraph_noted(
            &view, &placed, &contexts,
            litryn_text_paragraph_holding(&view.records, t.logical_start, false));
        const bool first = ends[0] == SIZE_MAX || (notes && !noted);
        if (first || noted == notes)
        {
            ends[0] = first ? i : ends[0];
            ends[1] = i;
            notes = noted;
        }
    }
    return LITRYN_OK;
}

/* The presentation of story `i`; NULL where it is one kept from an earlier publication that holds
 * neither end of the selection, of which some story holds both. */
static litryn_result story_get(litryn_live_session *s, size_t i, const size_t selected[2],
                               bool within, const litryn_native_presentation **out)
{
    const litryn_native_publication *const p = s->good.complete;
    *out = NULL;
    if (within && litryn_native_publication_story_retained(p, i) &&
        !litryn_native_publication_story_holds(p, i, selected[0]) &&
        !litryn_native_publication_story_holds(p, i, selected[1]))
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_story_current(s, i));
    return litryn_native_scene_child(snapshot_scene(&s->good), i, out);
}

/* An end outside the matched words may be in a text with no page or targets.
 * The innermost written body owns it, including on a page inside a paginate.
 * Only the ordinary outer text can also take a range clipped at its edge. */
static bool one_story(const litryn_publishing *graph, litryn_authored_handle body,
                      const size_t selected[2], const bool covered[2])
{
    litryn_publishing_view v;
    if (!graph || litryn_publishing_get(graph, &v) != LITRYN_OK)
    {
        return false;
    }
    const litryn_publishing_story *owner = NULL;
    const litryn_publishing_story *inside[2] = {NULL, NULL};
    for (size_t i = 0; i < v.written_story_count; ++i)
    {
        const litryn_publishing_story *story = v.stories + i;
        const litryn_authored_origin text = story->text;
        if (text.source_entry)
        {
            continue;
        }
        if (litryn_authored_handle_equal(story->body, body))
        {
            owner = story;
        }
        for (size_t k = 0; k < 2; ++k)
        {
            if (!covered[k] && selected[k] > text.start && selected[k] - text.start < text.length &&
                (!inside[k] || text.length < inside[k]->text.length))
            {
                inside[k] = story;
            }
        }
    }
    return owner && (inside[0] ? inside[0] == owner : covered[0] || !owner->repeated) &&
           (inside[1] ? inside[1] == owner : covered[1] || !owner->repeated);
}

litryn_result litryn_live_source_reach(litryn_live_session *s,
                                       litryn_authored_edit_selection selection,
                                       native_selection *out)
{
    const size_t length = s->state.source_length;
    *out = (native_selection){0};
    if (!selection.length || selection.start > length ||
        selection.length > length - selection.start)
    {
        return LITRYN_OK;
    }
    const size_t selected[2] = {selection.start, selection.start + selection.length};
    const litryn_native_scene *const scene = snapshot_scene(&s->good);
    litryn_native_scene_view stories = {.story_count = 1};
    bool within = false;
    if (scene)
    {
        TRY(litryn_native_scene_get(scene, &stories));
    }
    for (size_t i = 0; scene && i < stories.story_count; ++i)
    {
        within =
            within || (litryn_native_publication_story_holds(s->good.complete, i, selected[0]) &&
                       litryn_native_publication_story_holds(s->good.complete, i, selected[1]));
    }
    const litryn_native_presentation *reached = NULL;
    size_t at = 0;
    size_t first = 0;
    size_t last = 0;
    size_t matches = 0;
    bool covered[2] = {false, false};
    for (size_t i = 0; i < stories.story_count; ++i)
    {
        if (scene && matches && litryn_native_publication_stories_alike(s->good.complete, at, i))
        {
            continue;
        }
        const litryn_native_presentation *owner = &s->good.native;
        size_t ends[2] = {SIZE_MAX, SIZE_MAX};
        if (scene)
        {
            TRY(story_get(s, i, selected, within, &owner));
        }
        if (owner)
        {
            TRY(source_targets(s, owner, selected[0], selected[1], ends, covered));
        }
        if (ends[0] != SIZE_MAX)
        {
            reached = owner;
            at = i;
            first = ends[0];
            last = ends[1];
            ++matches;
        }
    }
    if (matches != 1)
    {
        return LITRYN_OK;
    }
    if ((!covered[0] || !covered[1]) &&
        !one_story(s->graph, reached->edits.story_content, selected, covered))
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_story_selection(s, reached, out));
    const litryn_forward_interval from = litryn_forward_interval_at(&reached->edits, NULL, first);
    const litryn_forward_interval to = litryn_forward_interval_at(&reached->edits, NULL, last);
    out->target = out->first_target = first;
    out->last_target = last;
    out->cross_target = first != last;
    out->source = selection;
    out->logical = from.logical_start;
    out->logical_length = to.logical_start + to.logical_length - from.logical_start;
    return LITRYN_OK;
}

static litryn_result place_source(litryn_live_session *s, litryn_authored_edit_selection selection,
                                  text_place *p, bool *found)
{
    native_selection reach;
    TRY(litryn_live_source_reach(s, selection, &reach));
    if (!reach.owner)
    {
        return LITRYN_OK;
    }
    p->owner = reach.owner;
    p->view = reach.view;
    p->start = selection.start;
    p->end = selection.start + selection.length;
    p->logical_start = reach.logical;
    p->logical_end = reach.logical + reach.logical_length;
    p->target = reach.first_target;
    return content_get(s, p, (const size_t[]){reach.first_target, reach.last_target}, found);
}

litryn_result litryn_live_text_place_get(litryn_live_session *s,
                                         litryn_live_format_selection selected, text_place *out,
                                         bool *found)
{
    *out = (text_place){0};
    *found = false;
    return selected.visual ? place_visual(s, selected.target, out, found)
                           : place_source(s, selected.source, out, found);
}

litryn_result litryn_live_caret_place(litryn_live_session *s, const native_selection *caret,
                                      text_place *out)
{
    *out = (text_place){.owner = caret->owner,
                        .view = caret->view,
                        .start = caret->source.start,
                        .end = caret->source.start,
                        .logical_start = caret->logical,
                        .logical_end = caret->logical,
                        .target = caret->target};
    return litryn_live_caret_content(s, caret, &out->content);
}

/* An end of the selection stays where it is where the words of `t` have no stop of their own there:
 * a selection cannot reach into the text a declared command was given, and what shows nothing, as a
 * soft hyphen or the spaces a paragraph ends with, is not among the places it takes. */
static void ends_settle(const text_place *place, litryn_format_text *t)
{
    for (size_t side = 0; side < 2; ++side)
    {
        const bool own = place->own[side] == litryn_format_selection_end(t, side);
        t->ends[side] = own ? (litryn_format_end){0} : place->ends[side];
    }
}

litryn_result litryn_live_text_read(litryn_live_session *s, text_place *place, bool compact,
                                    litryn_format_text *out)
{
    place->near = (litryn_forward_nearby){
        .targets = &place->owner->edits, .at = place->target, .view = &place->view};
    const litryn_format_text_request request = {.allocator = s->allocator,
                                                .source = s->source,
                                                .source_id = place->view.identity.source_id,
                                                .revision = s->state.revision,
                                                .syntax = s->syntax,
                                                .authored = document_authored(s),
                                                .content = place->content,
                                                .realized = litryn_forward_realized(&place->near),
                                                .start = place->start,
                                                .end = place->end,
                                                .compact = compact};
    const litryn_result r = litryn_format_text_read(&request, out);
    if (r == LITRYN_OK)
    {
        ends_settle(place, out);
    }
    return r;
}

litryn_result litryn_live_text_stands(const text_place *place, const litryn_format_text *t,
                                      bool *out)
{
    *out = true;
    for (size_t side = 0; *out && side < 2 && t->first < t->last; ++side)
    {
        const litryn_format_piece *const p =
            (const litryn_format_piece *)t->pieces.data + (side ? t->last - 1 : t->first);
        TRY(litryn_authored_handle_is_valid(p->node)
                ? LITRYN_OK
                : litryn_live_text_end(place, side ? p->end : p->start, side, out));
    }
    return LITRYN_OK;
}

/* The change -------------------------------------------------------------------------------- */

/* Whether a piece is in the script asked for, by the nearest one round it. */
static bool in_script(const litryn_format_text *t, const litryn_format_piece *p,
                      litryn_format_kind script)
{
    for (size_t k = p->scope; k != NONE;
         k = ((const litryn_format_scope *)t->scopes.data)[k].parent)
    {
        const litryn_format_kind kind = ((const litryn_format_scope *)t->scopes.data)[k].kind;
        if (kind == LITRYN_FORMAT_SUPERSCRIPT || kind == LITRYN_FORMAT_SUBSCRIPT)
        {
            return kind == script;
        }
    }
    return false;
}

litryn_authored_edit_capability litryn_live_text_refusal(const litryn_format_text *t)
{
    const litryn_format_scope *const scopes = t->scopes.data;
    litryn_authored_edit_capability why = t->first < t->last
                                              ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET
                                              : LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION;
    for (size_t i = 0; i < t->pieces.length; ++i)
    {
        const litryn_format_piece *const p = (const litryn_format_piece *)t->pieces.data + i;
        if (p->start >= t->request.end || p->end <= t->request.start)
        {
            continue;
        }
        if (p->scope != NONE && scopes[p->scope].kind == LITRYN_FORMAT_LISTING)
        {
            return LITRYN_AUTHORED_EDIT_UNSUPPORTED_PROFILE;
        }
        why = p->kind == LITRYN_FORMAT_TROUBLE ? LITRYN_AUTHORED_EDIT_UNSUPPORTED_MALFORMED_TEXT
                                               : why;
    }
    return why;
}

/* Whether the selected words show what is asked, and whether any of them can. */
static litryn_live_format_info state_of(const litryn_format_text *t,
                                        const litryn_format_change *change)
{
    const bool script = !strcmp(change->property, "script");
    const litryn_format_kind mark = change->mark;
    bool on = false, off = false;
    for (size_t i = t->first; i < t->last; ++i)
    {
        const litryn_format_piece *const p = (const litryn_format_piece *)t->pieces.data + i;
        if (litryn_format_piece_takes(t, p, change))
        {
            const bool is = script ? in_script(t, p, change->mark)
                                   : (p->shown == LITRYN_FORMAT_YES) == change->on;
            /* What writes its own words can lose a mark round it, and takes none. */
            const bool can = p->kind != LITRYN_FORMAT_LISTED || mark == LITRYN_FORMAT_FORMAT;
            on = on || is;
            off = off || (!is && can);
        }
    }
    return (litryn_live_format_info){.state = on && off ? LITRYN_LIVE_FORMAT_MIXED
                                              : on      ? LITRYN_LIVE_FORMAT_ON
                                              : off     ? LITRYN_LIVE_FORMAT_OFF
                                                        : LITRYN_LIVE_FORMAT_UNKNOWN,
                                     .set_on = on || off,
                                     .set_off = on || off,
                                     .reason = on || off ? LITRYN_AUTHORED_EDIT_CAPABLE
                                                         : litryn_live_text_refusal(t)};
}

/* The change's edits where the groups at `places` are open: the text read again there and the
 * change made in it. */
static litryn_result opened_edits(litryn_live_session *s, const litryn_format_text *t,
                                  const litryn_format_change *change, const litryn_vector *places,
                                  litryn_vector *edits, litryn_vector *bytes, size_t selection[2],
                                  litryn_authored_edit_capability *capability)
{
    litryn_live_opened opened;
    litryn_format_text again = {0};
    litryn_vector planned = {0};
    litryn_vector written = {0};
    litryn_result r = litryn_live_opened_start(s, places->data, places->length, &opened);
    r = r == LITRYN_OK ? litryn_vector_init(&planned, s->allocator, sizeof(litryn_source_edit),
                                            _Alignof(litryn_source_edit))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&written, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK && !opened.planned ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    if (r == LITRYN_OK)
    {
        const litryn_format_moved now = {.edits = opened.edits.data,
                                         .count = opened.edits.length,
                                         .revision = litryn_source_revision(s->source),
                                         .syntax = s->syntax,
                                         .authored =
                                             litryn_planned_revision_authored(opened.planned)};
        r = litryn_format_text_again(t, &now, &again);
    }
    r = r == LITRYN_OK ? litryn_format_text_change(&again, change) : r;
    r = r == LITRYN_OK ? litryn_format_text_edits(&again, &planned, &written, selection, capability)
                       : r;
    r = r == LITRYN_OK && planned.length
            ? litryn_live_opened_edits(s, &opened, planned.data, planned.length, NULL, edits, bytes)
            : r;
    litryn_format_text_destroy(&again);
    litryn_vector_destroy(&written);
    litryn_vector_destroy(&planned);
    litryn_live_opened_end(&opened);
    return r;
}

litryn_result litryn_live_text_edits(litryn_live_session *s, litryn_format_text *t,
                                     const litryn_format_change *change, litryn_vector *edits,
                                     litryn_vector *bytes, size_t selection[2],
                                     litryn_authored_edit_capability *capability)
{
    litryn_vector places;
    TRY(litryn_format_text_edits(t, edits, bytes, selection, capability));
    TRY(litryn_vector_init(&places, s->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r = litryn_format_groups_written(t, edits, &places);
    if (r == LITRYN_OK && places.length)
    {
        edits->length = bytes->length = 0;
        r = opened_edits(s, t, change, &places, edits, bytes, selection, capability);
    }
    litryn_vector_destroy(&places);
    return r;
}

/* The changed text's edits committed, and the selection they leave on the same words. A value is
 * checked by its parse and by its field's own check. */
static litryn_result change_commit(litryn_live_session *s, const text_place *place,
                                   litryn_format_text *t, const litryn_format_change *change,
                                   const litryn_live_paragraph_fields *fields, litryn_vector *edits,
                                   litryn_vector *bytes, litryn_live_format_info *info,
                                   litryn_live_update *update,
                                   litryn_authored_edit_post_selection *post)
{
    size_t selection[2];
    litryn_authored_edit_capability capability;
    TRY(litryn_live_text_edits(s, t, change, edits, bytes, selection, &capability));
    bool admitted = capability == LITRYN_AUTHORED_EDIT_CAPABLE;
    if (edits->length > s->policy.edits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (admitted && edits->length && fields)
    {
        TRY(litryn_live_planned_admits(s, fields, edits->data, edits->length, &admitted));
    }
    if (!admitted)
    {
        info->set_on = info->set_off = false;
        info->reason = capability != LITRYN_AUTHORED_EDIT_CAPABLE
                           ? capability
                           : LITRYN_AUTHORED_EDIT_UNSUPPORTED_SHARED_FORMAT;
        return LITRYN_OK;
    }
    if (!edits->length)
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_apply(s, s->state.epoch, s->state.revision, edits->data, edits->length,
                          update));
    *post =
        (litryn_authored_edit_post_selection){.source_id = t->request.source_id,
                                              .revision = s->state.revision,
                                              .start = selection[0],
                                              .length = selection[1] - selection[0],
                                              .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                              .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
                                              .kind = place->kinds[0],
                                              .end_kind = place->kinds[1],
                                              .backward = s->before.backward};
    s->post = *post;
    return LITRYN_OK;
}

static litryn_result text_change(litryn_live_session *s, const text_place *place,
                                 litryn_format_text *t, const litryn_format_change *change,
                                 bool apply, const litryn_live_paragraph_fields *fields,
                                 litryn_live_format_info *info, litryn_live_update *update,
                                 litryn_authored_edit_post_selection *post)
{
    bool stands;
    TRY(litryn_live_text_stands(place, t, &stands));
    if (!stands)
    {
        return LITRYN_OK;
    }
    TRY(litryn_live_text_shown(s, place, t, change));
    *info = state_of(t, change);
    if (!apply || !info->set_on)
    {
        return LITRYN_OK;
    }
    TRY(litryn_format_text_change(t, change));
    litryn_vector edits;
    litryn_vector bytes;
    TRY(litryn_vector_init(&edits, s->allocator, sizeof(litryn_source_edit),
                           _Alignof(litryn_source_edit)));
    litryn_result r = litryn_vector_init(&bytes, s->allocator, 1, 1);
    r = r == LITRYN_OK
            ? change_commit(s, place, t, change, fields, &edits, &bytes, info, update, post)
            : r;
    litryn_vector_destroy(&bytes);
    litryn_vector_destroy(&edits);
    return r;
}

litryn_format_change litryn_live_mark_change(litryn_authored_wrapper_kind kind, bool on)
{
    static const struct
    {
        const char *property, *value[2];
        litryn_format_kind mark;
    } marks[] = {
        [LITRYN_AUTHORED_WRAPPER_STRONG] = {"font-weight", {"400", "700"}, LITRYN_FORMAT_STRONG},
        [LITRYN_AUTHORED_WRAPPER_EMPHASIS] = {"italic", {"false", "true"}, LITRYN_FORMAT_EMPHASIS},
        [LITRYN_AUTHORED_WRAPPER_STRIKE] = {"strike", {"false", "true"}, LITRYN_FORMAT_STRIKE},
        [LITRYN_AUTHORED_WRAPPER_SUPERSCRIPT] = {"script",
                                                 {"none", "super"},
                                                 LITRYN_FORMAT_SUPERSCRIPT},
        [LITRYN_AUTHORED_WRAPPER_SUBSCRIPT] = {"script", {"none", "sub"}, LITRYN_FORMAT_SUBSCRIPT},
        [LITRYN_AUTHORED_WRAPPER_UNDERLINE] = {
            "underline", {"false", "true"}, LITRYN_FORMAT_FORMAT}};

    return (litryn_format_change){.property = marks[kind].property,
                                  .value = (const unsigned char *)marks[kind].value[on],
                                  .length = strlen(marks[kind].value[on]),
                                  .mark = marks[kind].mark,
                                  .on = on,
                                  .paragraphs = marks[kind].mark == LITRYN_FORMAT_FORMAT};
}

litryn_result litryn_live_text_format(litryn_live_session *s, litryn_live_format_selection selected,
                                      const litryn_format_change *change, bool apply, bool compact,
                                      const litryn_live_paragraph_fields *fields,
                                      litryn_live_format_info *out_info,
                                      litryn_live_update *out_update,
                                      litryn_authored_edit_post_selection *out_post)
{
    if (!s || !out_info || !out_update || !out_post)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_live_text_ready(s, selected));
    litryn_live_format_info info = {.reason = LITRYN_AUTHORED_EDIT_UNSUPPORTED_SELECTION};
    litryn_live_update update = {.revision = s->state.revision};
    litryn_authored_edit_post_selection post = {0};
    text_place place;
    bool found;
    TRY(litryn_live_text_place_get(s, selected, &place, &found));
    if (found && !strcmp(change->property, "style"))
    {
        TRY(litryn_live_style_named(s, place.view.identity.source_id, (const char *)change->value));
    }
    if (found)
    {
        litryn_format_text text;
        litryn_result r = litryn_live_text_read(s, &place, compact, &text);
        r = r == LITRYN_OK
                ? text_change(s, &place, &text, change, apply, fields, &info, &update, &post)
                : r;
        litryn_format_text_destroy(&text);
        TRY(r);
    }
    *out_info = info;
    *out_update = update;
    *out_post = post;
    return LITRYN_OK;
}
