#include "edit_general.h"
#include "live_session_internal.h"

/* Where a deletion leaves the caret: at the stop beside it where nothing is left at its place. */

/* A stop beside a caret, as the caret an edit leaves there: `taken` where a deletion took its
 * place, which is then the deletion's start; `paragraph` its story's (SIZE_MAX for a gap's). */
typedef struct stop_landing
{
    litryn_authored_edit_post_selection post;
    size_t paragraph;
    litryn_forward_target target;
    bool found, taken;
} stop_landing;

/* Whether what `edit` writes ends with the backslash of what stands after it (`\\--`). */
static bool escapes_next(const litryn_source_edit *edit)
{
    const unsigned char *const insert = edit->insert;
    size_t count = 0;
    while (count < edit->insert_length && insert[edit->insert_length - 1 - count] == '\\')
    {
        ++count;
    }
    return count % 2 != 0;
}

/* Whether the carets `a` and `b` of a story stand in one text: in one table's cell, in one note's
 * or in neither's. */
static litryn_result one_text(const litryn_live_session *s, const native_selection *a,
                              const native_selection *b, bool *out)
{
    const litryn_forward_targets *const targets = &a->owner->edits;
    const size_t from = a->source.start;
    const size_t to = b->source.start;
    litryn_authored_handle root;
    bool crosses = false;
    litryn_result r = litryn_authored_result_root_content(document_authored(s), &root);
    r = r == LITRYN_OK
            ? litryn_authored_cell_boundary(document_authored(s), root, from < to ? from : to,
                                            from < to ? to : from, &crosses)
            : r;
    *out = r == LITRYN_OK && !crosses &&
           litryn_forward_target_note(targets, a->target) ==
               litryn_forward_target_note(targets, b->target);
    return r;
}

/* The stop beside the caret `id` on `side` (-1 before, 1 after) after `edits`, or with `own` the
 * caret's own; with `past`, past the objects that take no room. found is false where its text has
 * none. */
static litryn_result landing_at(litryn_live_session *s, litryn_live_edit_target id, int side,
                                bool own, bool past, const litryn_source_edit *edits, size_t count,
                                stop_landing *out)
{
    *out = (stop_landing){.found = false};
    litryn_live_stops stops = {0};
    native_selection caret;
    litryn_result r = litryn_live_selection_get(s, id, &caret);
    r = r == LITRYN_OK ? litryn_live_stops_of(&caret, &stops) : r;
    r = r == LITRYN_OK
            ? litryn_native_edit_stop_get(stops.index, stops.view.identity, id.anchor, &stops.caret)
            : r;
    litryn_native_edit_stop beside = stops.caret;
    native_selection landing;
    litryn_forward_target kept;
    do
    {
        const litryn_native_edit_stop from = beside;
        bool stands = own;
        r = r == LITRYN_OK && !own ? litryn_live_stop_beside(&stops, &from, side, &beside, &stands)
                                   : r;
        if (r != LITRYN_OK || !stands)
        {
            return r;
        }
        own = false;
        id.target = beside.target;
        id.anchor = id.focus = beside.id;
        r = litryn_live_selection_get(s, id, &landing);
        r = r == LITRYN_OK ? one_text(s, &caret, &landing, &stands) : r;
        if (r != LITRYN_OK || !stands)
        {
            return r;
        }
        kept = litryn_forward_target_at(&landing.owner->edits, NULL, landing.target);
    } while (past && kept.kind == LITRYN_FORWARD_TARGET_OBJECT &&
             litryn_live_stands_apart(&landing, kept.logical_start));
    const size_t position = landing.source.start;
    size_t start = position;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t end = edits[i].start + edits[i].delete_length;
        if (edits[i].start < position && position < end)
        {
            out->taken = true;
            start -= position - edits[i].start;
        }
        else if (end <= position && (edits[i].start < position || side > 0))
        {
            start = start - edits[i].delete_length + edits[i].insert_length;
            start -= end == position && escapes_next(&edits[i]);
        }
    }
    out->found = true;
    out->target = kept;
    out->paragraph = litryn_live_selection_paragraph(&landing, landing.target);
    out->post = (litryn_authored_edit_post_selection){
        .source_id = landing.view.identity.source_id,
        .revision = id.revision + 1,
        .start = start,
        .start_affinity = landing.source.start_affinity,
        .end_affinity = landing.source.end_affinity,
        .kind = kept.kind == LITRYN_FORWARD_TARGET_BLANKLINE ? LITRYN_AUTHORED_EDIT_POST_BLANKLINE
                : kept.kind == LITRYN_FORWARD_TARGET_GAP ||
                        kept.kind == LITRYN_FORWARD_TARGET_EMPTY_STORY
                    ? LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                    : LITRYN_AUTHORED_EDIT_POST_TEXT};
    return LITRYN_OK;
}

litryn_result litryn_live_landing_beside(litryn_live_session *s, litryn_live_edit_target id,
                                         int side, const litryn_source_edit *edits, size_t count,
                                         litryn_authored_edit_post_selection *post, bool *found)
{
    stop_landing beside;
    const litryn_result r = landing_at(s, id, side, false, true, edits, count, &beside);
    *found = r == LITRYN_OK && beside.found;
    *post = *found ? beside.post : *post;
    /* An object's stop past the line ending its line ends with, which the deletion took (displayed
     * maths before a body's end), is at the object's end, where the deletion starts. */
    return r == LITRYN_OK && beside.taken &&
                   (beside.target.kind != LITRYN_FORWARD_TARGET_OBJECT || side > 0)
               ? LITRYN_ERROR_INVALID_ARGUMENT
               : r;
}

/* The target next to `target` on `side` (-1 before, 1 after) in its paragraph, of those in its line
 * that a deletion of [from, to) leaves: *held in the source; false where there is none. */
static bool target_beside(const litryn_live_session *s, const native_selection *proved,
                          size_t target, int side, size_t from, size_t to,
                          litryn_forward_target *out, litryn_authored_origin *held)
{
    const litryn_forward_targets *const targets = &proved->owner->edits;
    const size_t count = litryn_forward_target_count(targets);
    const size_t paragraph = litryn_live_selection_paragraph(proved, target);
    for (size_t i = target; side > 0 ? ++i < count : i-- > 0;)
    {
        *out = litryn_forward_target_at(targets, NULL, i);
        if (out->kind == LITRYN_FORWARD_TARGET_GAP)
        {
            continue;
        }
        if (litryn_live_selection_paragraph(proved, i) != paragraph ||
            litryn_edit_node_whole(document_authored(s), out->owner, held) != LITRYN_OK ||
            held->source_entry)
        {
            return false;
        }
        const bool apart = out->kind == LITRYN_FORWARD_TARGET_OBJECT &&
                           litryn_live_stands_apart(proved, out->logical_start);
        if (!apart && !(from <= held->start && held->start + held->length <= to))
        {
            return true;
        }
    }
    return false;
}

/* Where an object starts that `edits`, deleting the texts from `first` to `last`, leave next after
 * them with no text before it in its line: the caret's place, the object's own first stop. SIZE_MAX
 * where there is none. */
static size_t before_object(const litryn_live_session *s, const native_selection *proved,
                            size_t first, size_t last, const litryn_source_edit *edits,
                            size_t count)
{
    const size_t from = edits[0].start;
    const size_t to = edits[count - 1].start + edits[count - 1].delete_length;
    litryn_forward_target beside;
    litryn_authored_origin held;
    if (!target_beside(s, proved, last, 1, from, to, &beside, &held) ||
        beside.kind != LITRYN_FORWARD_TARGET_OBJECT || held.start < to)
    {
        return SIZE_MAX;
    }
    size_t start = held.start;
    for (size_t i = 0; i < count; ++i)
    {
        start = start - edits[i].delete_length + edits[i].insert_length;
    }
    /* Two paragraphs that do not join (two cells) keep the caret in the first. */
    const bool joined = start == from || litryn_live_selection_paragraph(proved, first) ==
                                             litryn_live_selection_paragraph(proved, last);
    return joined && !(target_beside(s, proved, first, -1, from, to, &beside, &held) &&
                       beside.kind == LITRYN_FORWARD_TARGET_TEXT)
               ? start
               : SIZE_MAX;
}

litryn_result litryn_live_landing_kept(litryn_live_session *s, litryn_live_edit_target id,
                                       const native_selection *proved,
                                       const litryn_source_edit *edits, size_t count,
                                       litryn_authored_edit_post_selection *post)
{
    size_t first;
    size_t last;
    const bool whole = litryn_live_texts_taken(s, proved, &first, &last);
    size_t written = edits[count - 1].start; /* The edits' end. */
    for (size_t i = 0; i < count; ++i)
    {
        written += edits[i].insert_length;
        written -= i + 1 < count ? edits[i].delete_length : 0;
    }
    size_t noted = 0;
    litryn_result r = litryn_general_edit_note_ending(s->source, s->state.revision, s->syntax, NULL,
                                                      edits[0].start, &noted);
    if (r != LITRYN_OK || id.anchor == id.focus || post->length ||
        post->kind != LITRYN_AUTHORED_EDIT_POST_TEXT || !whole ||
        /* Before a comment's lines, at the text before them. */
        (noted && post->start < edits[0].start))
    {
        return r;
    }
    const size_t object = before_object(s, proved, first, last, edits, count);
    if (object != SIZE_MAX)
    {
        post->start = object;
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        return r;
    }
    if (post->start > written)
    {
        return r; /* Past a comment's lines, at the text after them. */
    }
    litryn_live_stops stops;
    litryn_native_edit_stop ends[2];
    r = litryn_live_stops_of(proved, &stops);
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        r = litryn_native_edit_stop_get(stops.index, stops.view.identity, i ? id.focus : id.anchor,
                                        &ends[i]);
    }
    const size_t paragraphs[2] = {litryn_live_selection_paragraph(proved, first),
                                  litryn_live_selection_paragraph(proved, last)};
    const bool shows = litryn_live_shows_more(proved, paragraphs[0]) ||
                       litryn_live_shows_more(proved, paragraphs[1]);
    const size_t forward =
        r == LITRYN_OK && litryn_native_edit_stop_order(&ends[0], &ends[1]) < 0 ? 0u : 1u;
    stop_landing beside[2] = {{.found = false}, {.found = false}};
    for (size_t i = 0; r == LITRYN_OK && i < 2; ++i)
    {
        const litryn_native_edit_stop *const end = &ends[i ? 1 - forward : forward];
        const size_t target = end->target - proved->index_target;
        id.target = end->target;
        id.anchor = id.focus = end->id;
        const litryn_forward_target taken =
            litryn_forward_target_at(&proved->owner->edits, NULL, i ? last : first);
        /* An end that only touches a text the deletion leaves is that text's stop itself. */
        r = landing_at(s, id, i ? 1 : -1, i ? target > last : target < first, !shows, edits, count,
                       &beside[i]);
        const litryn_forward_target *const at = &beside[i].target;
        beside[i].found =
            beside[i].found && paragraphs[i] != SIZE_MAX &&
            (shows ? beside[i].paragraph == paragraphs[i]
                   : at->scoped == taken.scoped &&
                         (!at->scoped || litryn_authored_handle_equal(at->scope, taken.scope)));
    }
    const bool reached = (beside[0].found && beside[0].post.start == post->start) ||
                         (beside[1].found && beside[1].post.start == post->start);
    if (r == LITRYN_OK && !reached && (beside[0].found || beside[1].found))
    {
        *post = beside[beside[0].found ? 0 : 1].post;
        r = beside[0].found ? litryn_live_space_passed(s, proved, edits, count, post) : r;
    }
    if (r == LITRYN_OK && shows && beside[0].found && !beside[1].found)
    {
        /* An object left alone in its paragraph ends past the line ending after it. */
        post->start_affinity = post->end_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    }
    return r;
}
