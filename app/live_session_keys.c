#include "live_session_internal.h"
#include <string.h>

litryn_result litryn_live_story_break(litryn_live_session *s, const native_selection *proved,
                                      size_t position, litryn_source_edit *edits,
                                      litryn_authored_edit_post_selection *post,
                                      litryn_live_key_storage *buffer)
{
    const litryn_forward_targets *targets = &proved->owner->edits;
    litryn_result r = LITRYN_OK;
    /* Enter at a story's end reuses the line ending before its closing brace as the
     * separator. The brace keeps its own line: the same ending follows the new marker. */
    unsigned char *story_end = buffer->story_end;
    size_t story_ending = 0;
    unsigned char story_last[2] = {0, 0};
    if (!edits[0].delete_length && targets->story_authored && edits[0].start &&
        edits[0].insert_length <= sizeof(buffer->story_end) - 2)
    {
        litryn_authored_origin whole;
        r = litryn_edit_node_whole(document_authored(s), targets->story_content, &whole);
        if (r == LITRYN_OK && !whole.source_entry &&
            edits[0].start == whole.start + whole.length - 1)
        {
            const size_t back = edits[0].start >= 2 ? 2 : 1;
            r = litryn_source_copy(s->source, s->state.revision, edits[0].start - back, back,
                                   story_last + 2 - back);
            story_ending = r != LITRYN_OK                                   ? 0
                           : story_last[1] == '\n' && story_last[0] == '\r' ? 2
                           : story_last[1] == '\n' || story_last[1] == '\r' ? 1
                                                                            : 0;
            if (story_ending)
            {
                memcpy(story_end, edits[0].insert, edits[0].insert_length);
                memcpy(story_end + edits[0].insert_length, story_last + 2 - story_ending,
                       story_ending);
                edits[0].insert = story_end;
                edits[0].insert_length += story_ending;
            }
        }
    }
    /* Enter on an empty story's caret line makes two real paragraphs and moves to the
     * second, as Enter does on any empty paragraph. The caret line itself is not one. An empty
     * item's, whose Enter ends its list, and an empty heading's or caption's, whose Enter writes
     * an empty paragraph after it, are planned whole, elsewhere. Each marker is bare: a line ending
     * or the story's closing brace follows it. */
    static const char *const two_paragraphs[] = {"\\blankline\n\n\\blankline",
                                                 "\\blankline\r\n\r\n\\blankline",
                                                 "\\blankline\r\r\\blankline"};
    if (r == LITRYN_OK && !edits[0].delete_length && edits[0].start == position &&
        litryn_forward_target_at(targets, NULL, proved->target).kind ==
            LITRYN_FORWARD_TARGET_EMPTY_STORY)
    {
        const char *spelled = two_paragraphs[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
        const size_t spelled_length = strlen(spelled);
        memcpy(story_end, spelled, spelled_length);
        memcpy(story_end + spelled_length, story_last + 2 - story_ending, story_ending);
        edits[0] = (litryn_source_edit){.start = edits[0].start,
                                        .insert = story_end,
                                        .insert_length = spelled_length + story_ending};
        post->start = edits[0].start + spelled_length - (sizeof("\\blankline") - 1);
        post->length = 0;
        post->kind = LITRYN_AUTHORED_EDIT_POST_BLANKLINE;
    }
    return r;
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
    return litryn_edit_range_flow_child(a, targets->story_content, position, &child, &index,
                                        &work) == LITRYN_OK &&
           litryn_authored_handle_equal(child, x.owner);
}

void litryn_live_extend_key(litryn_live_session *s, litryn_live_edit_target id,
                            const native_selection *selection, litryn_live_edit_action action,
                            unsigned repeats, litryn_source_edit *edit,
                            litryn_authored_edit_post_selection *post,
                            litryn_live_key_storage *storage)
{
    const size_t width = sizeof("\\blankline") - 1;
    const size_t position = selection->source.start;
    const litryn_forward_targets *targets = &selection->owner->edits;
    litryn_authored_origin body;
    if (post->kind != LITRYN_AUTHORED_EDIT_POST_BLANKLINE || !bare(selection, position) ||
        litryn_edit_node_whole(targets->story_authored, targets->story_content, &body) !=
            LITRYN_OK ||
        body.source_entry || !body.length || body.start + body.length - 1 != position + width)
    {
        return;
    }
    /* At the closing brace, each Enter appends exactly this separator and marker.
     * Each Backspace removes one such unit, leaving the marker before it in place.
     * Keep the last marker for its own key, which restores the empty body. */
    static const char *const units[] = {"\n\n\\blankline", "\r\n\r\n\\blankline",
                                        "\r\r\\blankline"};
    const char *unit = units[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
    const size_t stride = strlen(unit);
    if (action == LITRYN_LIVE_EDIT_PARAGRAPH_BREAK && !edit->delete_length &&
        edit->start == position + width && edit->insert_length == stride &&
        !memcmp(edit->insert, unit, stride) && post->start == position + stride &&
        stride * (1 + repeats) <= SIZE_MAX - edit->start)
    {
        for (unsigned i = 0; i <= repeats; ++i)
        {
            memcpy(storage->bytes + i * stride, unit, stride);
        }
        edit->insert = storage->bytes;
        edit->insert_length = stride * (1 + repeats);
        post->start += stride * repeats;
        s->run = (litryn_live_key_run){.stride = stride, .repeats = repeats};
    }
    else if (action == LITRYN_LIVE_EDIT_DELETE_BACKWARD && !edit->insert_length &&
             edit->delete_length == stride && edit->start + stride == position + width &&
             post->start + stride == position)
    {
        native_selection previous;
        for (unsigned i = 0; i <= repeats; ++i)
        {
            if (i && edit->start < stride)
            {
                break;
            }
            const size_t at = i ? edit->start - stride : edit->start;
            unsigned char bytes[sizeof("\r\n\r\n\\blankline") - 1];
            if (at < width ||
                litryn_source_copy(s->source, id.revision, at, stride, bytes) != LITRYN_OK ||
                memcmp(bytes, unit, stride) || !litryn_live_previous_stop(s, &id, &previous) ||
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
                s->run.repeats = i;
            }
        }
    }
}

const litryn_source *litryn_live_source(const litryn_live_session *s)
{
    return s ? s->source : NULL;
}

void litryn_live_source_adopt(litryn_live_session *s, const litryn_source_text *text)
{
    litryn_source_text_adopt(s->source, text);
}
