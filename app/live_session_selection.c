#include "authored_edit.h"
#include "live_session_internal.h"
#include "text_object_place.h"
#include <string.h>

/* Where the command's caret or selection stands (litryn_live_before), by the source places of its
 * two stops, its moving end the second; `anchor` the first's stop, `last_target` the second's
 * target. */
static litryn_result record_before(litryn_live_session *s, const litryn_native_presentation *owner,
                                   const litryn_evaluated_snapshot *view, size_t anchor,
                                   size_t last_target, const litryn_native_edit_source *from,
                                   const litryn_native_edit_source *to)
{
    litryn_native_edit_cell cell;
    bool hangs = false;
    litryn_result r = litryn_native_edit_read_cell(owner->interaction.geometry, anchor / 2, &cell);
    if (r == LITRYN_OK && anchor % 2)
    {
        r = litryn_native_edit_hanging(owner->interaction.geometry, anchor / 2, &hangs);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    const bool backward = to->position < from->position;
    const litryn_native_edit_source *first = backward ? to : from;
    const litryn_native_edit_source *last = backward ? from : to;
    s->before = (litryn_authored_edit_post_selection){
        .source_id = view->identity.source_id,
        .revision = view->identity.revision,
        .start = first->position,
        .length = last->position - first->position,
        .start_affinity = first->affinity,
        .end_affinity = last->affinity,
        .kind = litryn_live_target_post_kind(&owner->edits, backward ? last_target : cell.target),
        .end_kind =
            litryn_live_target_post_kind(&owner->edits, backward ? cell.target : last_target),
        .upstream = hangs,
        .backward = backward};
    return LITRYN_OK;
}

litryn_result litryn_live_story_selection(const litryn_live_session *s,
                                          const litryn_native_presentation *owner,
                                          native_selection *out)
{
    *out = (native_selection){.owner = owner,
                              .story = SIZE_MAX,
                              .scene = snapshot_scene(&s->good),
                              .index = owner->interaction.geometry};
    litryn_result r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &out->view);
    if (r == LITRYN_OK && out->scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(out->scene, &current);
        out->index = current.interaction;
        r = r == LITRYN_OK ? litryn_native_scene_first_target(out->scene, owner, &out->index_target)
                           : r;
    }
    return r;
}

litryn_result litryn_live_selection_get(litryn_live_session *s, litryn_live_edit_target id,
                                        native_selection *out)
{
    if (!s || !out || !s->policy.editable || !s->policy.native || !s->state.derived)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_result r = association(s, id.epoch, id.revision);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (s->state.edit_operations == 1000000)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_live_snapshot *good = &s->good.info;
    if (!good->publication || good->epoch != id.epoch || good->generation != id.generation ||
        good->revision != id.revision || good->attempt != id.attempt ||
        good->publication != id.publication)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_native_scene *scene = snapshot_scene(&s->good);
    const litryn_native_presentation *owner = &s->good.native;
    const litryn_native_edit *index = owner->interaction.geometry;
    size_t index_target = 0;
    size_t story = s->good.story;
    if (scene)
    {
        litryn_native_scene_view current;
        r = litryn_native_scene_get(scene, &current);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (id.evaluation != current.identity.evaluation ||
            id.resources != current.identity.resources)
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        litryn_native_scene_ref target;
        litryn_native_scene_ref anchor;
        litryn_native_scene_ref focus;
        r = litryn_native_scene_target(scene, current.identity, id.target, &target);
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_stop(scene, current.identity, id.anchor, &anchor);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_stop(scene, current.identity, id.focus, &focus);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (target.story != anchor.story || target.story != focus.story)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t visits;
        r = litryn_native_edit_range_stands(current.interaction, current.identity, id.anchor,
                                            id.focus, &visits);
        if (r == LITRYN_OK)
        {
            r = litryn_live_story_current(s, target.story);
        }
        if (r == LITRYN_OK)
        {
            r = litryn_native_scene_child(scene, target.story, &owner);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
#ifdef LITRYN_TEXT_OPTIMIZER
        s->typed_page = litryn_native_publication_story_page(s->good.complete, target.story);
#endif
        story = target.story;
        index = current.interaction;
        index_target = id.target - target.local;
        id.target = target.local;
        id.anchor = anchor.local;
        id.focus = focus.local;
    }
    litryn_evaluated_snapshot view;
    r = litryn_evaluated_get(litryn_render_frame_semantics(owner->frame), &view);
    if (r != LITRYN_OK)
    {
        return r;
    }
    if ((!scene && view.identity.evaluation != id.evaluation) ||
        litryn_font_resources_namespace(litryn_font_opentype_resources(s->fonts)) != id.resources)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const litryn_forward_targets *targets = &owner->edits;
    if (id.target >= litryn_forward_target_count(targets))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_native_edit_capture *geometry = &owner->interaction;
    litryn_native_edit_view descriptors;
    r = litryn_native_edit_get(geometry->geometry, &descriptors);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_native_edit_stop anchor;
    litryn_native_edit_stop focus;
    r = litryn_native_edit_stop_get(geometry->geometry, descriptors.identity, id.anchor, &anchor);
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_stop_get(geometry->geometry, descriptors.identity, id.focus, &focus);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    if (anchor.target != id.target || id.anchor >= geometry->stop_count ||
        id.focus >= geometry->stop_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* In a publication the range was proved on its index above, over these same cells, and
     * the story keeps only its descriptors; a selected story is its own index. */
    if (!scene)
    {
        size_t visits;
        r = litryn_native_edit_range_stands(geometry->geometry, descriptors.identity, id.anchor,
                                            id.focus, &visits);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_native_edit_source_reader sources = {.capture = geometry};
    litryn_native_edit_source left;
    litryn_native_edit_source right;
    r = litryn_native_edit_source_read(&sources, id.anchor, &left);
    if (r == LITRYN_OK)
    {
        r = litryn_native_edit_source_read(&sources, id.focus, &right);
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    size_t first_target = anchor.target;
    size_t last_target = focus.target;
    if (!s->before.source_id.value && left.position != SIZE_MAX && right.position != SIZE_MAX)
    {
        r = record_before(s, owner, &view, id.anchor, focus.target, &left, &right);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    if (left.position > right.position)
    {
        first_target = focus.target;
        last_target = anchor.target;
        litryn_native_edit_source t = left;
        left = right;
        right = t;
    }
    if (left.position == right.position)
    {
        /* Coincident source positions may be distinct wrap placements. The
         * active focus supplies the affinity of a collapsed selection. */
        left = right;
    }
    litryn_authored_edit_selection selection = {left.position, right.position - left.position,
                                                left.affinity, right.affinity};
    if (selection.length)
    {
        selection.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        selection.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    }
    size_t logical = anchor.logical < focus.logical ? anchor.logical : focus.logical;
    size_t logical_length = anchor.logical < focus.logical ? focus.logical - anchor.logical
                                                           : anchor.logical - focus.logical;
    *out = (native_selection){.view = view,
                              .owner = owner,
                              .story = story,
                              .target = id.target,
                              .source = selection,
                              .first_target = first_target,
                              .last_target = last_target,
                              .logical = logical,
                              .logical_length = logical_length,
                              .cross_target = anchor.target != focus.target,
                              .scene = scene,
                              .index = index,
                              .index_target = index_target};
    return LITRYN_OK;
}

litryn_result litryn_live_stops_of(const native_selection *proved, litryn_live_stops *out)
{
    const litryn_forward_targets *const targets = &proved->owner->edits;
    *out = (litryn_live_stops){.index = proved->index};
    out->runs[0] = proved->index_target;
    out->runs[1] = out->runs[0] + targets->row_targets;
    out->runs[2] = out->runs[0] + litryn_forward_target_count(targets);
    return litryn_native_edit_get(out->index, &out->view);
}

litryn_result litryn_live_stops_at(litryn_live_session *s, litryn_live_edit_target id,
                                   litryn_live_stops *out)
{
    native_selection proved;
    litryn_result r = litryn_live_selection_get(s, id, &proved);
    r = r == LITRYN_OK ? litryn_live_stops_of(&proved, out) : r;
    return r == LITRYN_OK
               ? litryn_native_edit_stop_get(out->index, out->view.identity, id.anchor, &out->caret)
               : r;
}

bool litryn_live_selection_shows(const native_selection *proved, const void *text, size_t length)
{
    const unsigned char *const bytes = text;
    litryn_text_cursor cursor = {0};
    bool same = proved->first_target == proved->last_target && proved->logical_length == length;
    for (size_t i = 0; same && i < length; ++i)
    {
        same = litryn_text_byte_at(&proved->view.records, &cursor, proved->logical + i) == bytes[i];
    }
    return same;
}

litryn_result litryn_live_selection_edge(litryn_live_session *s, litryn_live_edit_target id,
                                         bool last, litryn_live_edit_target *caret)
{
    native_selection proved;
    litryn_live_stops stops;
    litryn_native_edit_stop ends[2];
    litryn_result r = litryn_live_selection_get(s, id, &proved);
    r = r == LITRYN_OK ? litryn_live_stops_of(&proved, &stops) : r;
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        r = litryn_native_edit_stop_get(stops.index, stops.view.identity, i ? id.focus : id.anchor,
                                        &ends[i]);
    }
    if (r == LITRYN_OK)
    {
        const bool backward = litryn_native_edit_stop_order(&ends[0], &ends[1]) >= 0;
        const litryn_native_edit_stop *const at = &ends[backward != last];
        *caret = id;
        caret->target = at->target;
        caret->anchor = caret->focus = at->id;
    }
    return r;
}

litryn_result litryn_live_stop_beside(const litryn_live_stops *in,
                                      const litryn_native_edit_stop *from, int side,
                                      litryn_native_edit_stop *out, bool *found)
{
    *found = false;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_native_edit_hit hit;
        const litryn_result r = litryn_native_edit_stop_beside(
            in->index, in->view.identity, from, in->runs[i], in->runs[i + 1], side > 0, &hit);
        if (r != LITRYN_OK)
        {
            return r;
        }
        if (hit.outcome == LITRYN_NATIVE_EDIT_CARET &&
            (!*found || litryn_native_edit_stop_order(&hit.stop, out) * side < 0))
        {
            *found = true;
            *out = hit.stop;
        }
    }
    return LITRYN_OK;
}

/* Text written where there is a place for it, and counted either way. */
typedef struct text_copy
{
    unsigned char *bytes;
    size_t capacity, length;
    litryn_vector *code; /* Code takes text alone and writes literal line endings. */
    litryn_vector shown; /* Text that shows other bytes than it holds (litryn_text_shown_at). */
    bool whole;
} text_copy;

static litryn_result copy_put(text_copy *out, const void *bytes, size_t length)
{
    if (out->code)
    {
        return length ? litryn_vector_append(out->code, bytes, length) : LITRYN_OK;
    }
    if (length > SIZE_MAX - out->length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (out->bytes && (out->capacity < out->length || out->capacity - out->length < length))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (out->bytes && length)
    {
        memcpy(out->bytes + out->length, bytes, length);
    }
    out->length += length;
    return LITRYN_OK;
}

/* Code replaces exactly what it reads. Omitting an object, interpreting generated
 * words as authored text or substituting a stand-in would lose source. */
static bool code_word(const litryn_evaluated_snapshot *view, litryn_text_cursor *at,
                      litryn_text_item item)
{
    if (item.kind == LITRYN_TEXT_ITEM_OBJECT)
    {
        return false;
    }
    for (size_t i = 0; i < item.mapping_count; ++i)
    {
        const litryn_text_mapping m =
            litryn_text_mapping_at(&view->records, at, item.first_mapping + i);
        if ((m.owner.domain != LITRYN_FLOW_AUTHORED &&
             m.owner.domain != LITRYN_FLOW_SOURCE_TRIVIA) ||
            m.origin.source_entry || m.role == LITRYN_TEXT_ITEM_MALFORMED)
        {
            return false;
        }
    }
    return true;
}

static litryn_result copy_ending(text_copy *out)
{
    return out->code ? copy_put(out, "\n", 1)
                     : copy_put(out, LITRYN_EDIT_PARAGRAPH_BREAK,
                                sizeof(LITRYN_EDIT_PARAGRAPH_BREAK) - 1);
}

/* The shown text from `at` to `finish`, in one paragraph. An inline object (LANGUAGE §5) is no text
 * (its U+FFFC would paste as a character) and is left out; a listing's line ends as a paragraph
 * does, and any other line break is a line feed. *item goes on from the items before `at`. */
static litryn_result copy_shown(const litryn_evaluated_snapshot *view, litryn_text_cursor *chunk,
                                size_t *item, size_t at, size_t finish, text_copy *out)
{
    litryn_text_cursor mapping = {0};
    while (at < finish)
    {
        size_t stop = finish;
        size_t next = finish;
        bool line = false;
        for (; *item < view->item_count; ++*item)
        {
            const litryn_text_item held = litryn_evaluated_item_at(view, chunk, *item);
            if (held.logical_start >= finish)
            {
                break;
            }
            if (out->code && held.logical_start + held.logical_length > at &&
                !code_word(view, &mapping, held))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            line = held.kind == LITRYN_TEXT_ITEM_HARD_BREAK &&
                   (out->code || litryn_evaluated_context(view, held.context)->literal ==
                                     LITRYN_TYPOGRAPHY_LITERAL_LISTING);
            if ((line || held.kind == LITRYN_TEXT_ITEM_OBJECT) &&
                held.logical_start + held.logical_length > at)
            {
                stop = held.logical_start > at ? held.logical_start : at;
                next = held.logical_start + held.logical_length;
                break;
            }
            line = false;
        }
        litryn_text_cursor held = {0};
        const unsigned char *shown = NULL;
        litryn_result r = LITRYN_OK;
        if (stop > at)
        {
            r = litryn_text_shown_at(&view->records, &held, at, stop - at, &out->shown, &shown);
            r = r == LITRYN_OK && !shown ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        }
        r = r == LITRYN_OK ? copy_put(out, shown, stop - at) : r;
        r = r == LITRYN_OK && line ? copy_ending(out) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        at = next;
    }
    return LITRYN_OK;
}

static litryn_result read_selection(const native_selection *proof, text_copy *out)
{
    const size_t first = litryn_live_selection_paragraph(proof, proof->first_target);
    const size_t last = litryn_live_selection_paragraph(proof, proof->last_target);
    const litryn_evaluated_snapshot *view = &proof->view;
    if (first > last || last >= view->paragraph_count || proof->logical > view->text_length ||
        proof->logical_length > view->text_length - proof->logical)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t end = proof->logical + proof->logical_length;
    const litryn_text_paragraph left = litryn_text_paragraph_get(&view->records, first);
    const litryn_text_paragraph right = litryn_text_paragraph_get(&view->records, last);
    if (proof->logical < left.logical_start ||
        proof->logical - left.logical_start > left.logical_length || end < right.logical_start ||
        end - right.logical_start > right.logical_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    out->whole =
        proof->logical == left.logical_start && end == right.logical_start + right.logical_length;
    litryn_result result = LITRYN_OK;
    litryn_text_cursor chunk = {0};
    litryn_text_cursor placed = {0};
    size_t probes = 0;
    size_t item = litryn_text_item_search(&view->records, &chunk, LITRYN_TEXT_ITEM_ENDS_PAST,
                                          proof->logical, 0, &probes);
    for (size_t i = first; result == LITRYN_OK && i <= last; ++i)
    {
        const litryn_text_paragraph p = litryn_text_paragraph_at(&view->records, &placed, i);
        if (out->code && p.record->list_marker)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        result = copy_shown(view, &chunk, &item, i == first ? proof->logical : p.logical_start,
                            i == last ? end : p.logical_start + p.logical_length, out);
        if (result == LITRYN_OK && i != last)
        {
            /* An item's marker and its text are one line. */
            result = p.record->list_marker ? copy_put(out, "\t", 1) : copy_ending(out);
        }
    }
    return result;
}

static litryn_result selected_text(litryn_allocator a, const native_selection *proof,
                                   text_copy *out)
{
    litryn_result r = litryn_vector_init(&out->shown, a, 1, 1);
    r = r == LITRYN_OK ? read_selection(proof, out) : r;
    litryn_vector_destroy(&out->shown);
    return r;
}

litryn_result litryn_live_selected_code(const native_selection *proof, litryn_vector *bytes,
                                        bool *whole)
{
    text_copy out = {.code = bytes};
    const litryn_result r = selected_text(bytes->allocator, proof, &out);
    *whole = out.whole;
    return r;
}

litryn_result litryn_live_extract(litryn_live_session *s, litryn_live_edit_target id,
                                  void *destination, size_t capacity, size_t *length)
{
    if (!length || (!destination && capacity))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    native_selection proof;
    litryn_result result = litryn_live_selection_get(s, id, &proof);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (!proof.source.length && !proof.logical_length)
    {
        *length = 0;
        return LITRYN_OK;
    }
    text_copy out = {.bytes = destination, .capacity = capacity};
    result = selected_text(s->allocator, &proof, &out);
    if (result != LITRYN_OK)
    {
        return result;
    }
    *length = out.length;
    if (destination)
    {
        litryn_live_copied_keep(s, &proof, false, destination, out.length);
    }
    return LITRYN_OK;
}

/* Whether the source range of `proved` holds all that the text `target` is written in. */
static bool text_held(const litryn_live_session *s, const native_selection *proved,
                      const litryn_forward_target *target)
{
    litryn_authored_origin text;
    return target->kind == LITRYN_FORWARD_TARGET_TEXT &&
           litryn_edit_node_whole(document_authored(s), target->owner, &text) == LITRYN_OK &&
           !text.source_entry && proved->source.start <= text.start &&
           text.start + text.length <= proved->source.start + proved->source.length;
}

bool litryn_live_caret_line(const litryn_forward_targets *targets, litryn_forward_cursor *near,
                            size_t target)
{
    const litryn_forward_target_kind kind = litryn_forward_target_at(targets, near, target).kind;
    return kind == LITRYN_FORWARD_TARGET_BLANKLINE || kind == LITRYN_FORWARD_TARGET_EMPTY_STORY;
}

bool litryn_live_texts_taken(const litryn_live_session *s, const native_selection *proved,
                             size_t *first, size_t *last)
{
    const litryn_forward_targets *const targets = &proved->owner->edits;
    const size_t end = proved->logical + proved->logical_length;
    *first = proved->first_target;
    *last = proved->last_target;
    litryn_forward_cursor near = {0};
    litryn_forward_target a = litryn_forward_target_at(targets, &near, *first);
    while (*first < *last && a.logical_start + a.logical_length <= proved->logical &&
           !litryn_live_caret_line(targets, &near, *first))
    {
        a = litryn_forward_target_at(targets, &near, ++*first);
    }
    litryn_forward_target b = litryn_forward_target_at(targets, &near, *last);
    while (*last > *first && b.logical_start >= end &&
           !litryn_live_caret_line(targets, &near, *last))
    {
        b = litryn_forward_target_at(targets, &near, --*last);
    }
    return (proved->logical <= a.logical_start || text_held(s, proved, &a)) &&
           (end >= b.logical_start + b.logical_length || text_held(s, proved, &b));
}

bool litryn_live_stands_apart(const native_selection *proved, size_t logical)
{
    litryn_text_object_stand stand;
    const litryn_text_object *const object = litryn_text_object_at(&proved->view.records, logical);
    return object && litryn_text_object_in_line(object, &stand);
}

bool litryn_live_shows_more(const native_selection *proved, size_t paragraph)
{
    if (paragraph == SIZE_MAX)
    {
        return true;
    }
    const size_t end = proved->logical + proved->logical_length;
    const litryn_text_paragraph shown = litryn_text_paragraph_get(&proved->view.records, paragraph);
    litryn_text_cursor chunk = {0};
    for (size_t i = shown.first_mapping; i < shown.first_mapping + shown.mapping_count; ++i)
    {
        const litryn_text_mapping m = litryn_text_mapping_at(&proved->view.records, &chunk, i);
        if (m.logical_length && m.role != LITRYN_TEXT_ITEM_ORDINARY_SPACE &&
            (m.logical_start < proved->logical || m.logical_start + m.logical_length > end) &&
            !(m.role == LITRYN_TEXT_ITEM_OBJECT &&
              litryn_live_stands_apart(proved, m.logical_start)))
        {
            return true;
        }
    }
    return false;
}
