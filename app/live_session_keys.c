#include "edit_general.h"
#include "live_session_internal.h"
#include "source_form.h"
#include <string.h>

litryn_result litryn_live_first_text(litryn_live_session *s, bool story, litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     unsigned char **buffer, size_t *size, size_t *lead)
{
    *buffer = NULL;
    *size = 0;
    *lead = 0;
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
                                          false, (const char *)text, length, &bytes, lead)
                       : r;
    r = r == LITRYN_OK ? litryn_allocate(s->allocator, bytes.length, 1, (void **)buffer) : r;
    if (r == LITRYN_OK)
    {
        memcpy(*buffer, bytes.data, bytes.length);
        *size = bytes.length;
        post->start = post->start - edit->start + place + *lead;
        /* What it replaced, the spaces and line endings of the body, stays. */
        *edit = (litryn_source_edit){.start = place, .insert = *buffer, .insert_length = *size};
    }
    litryn_vector_destroy(&bytes);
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

litryn_result litryn_live_extend_key(litryn_live_session *s, litryn_live_edit_target id,
                                     const native_selection *selection,
                                     litryn_live_edit_action action, unsigned repeats,
                                     litryn_source_edit *edit,
                                     litryn_authored_edit_post_selection *post,
                                     litryn_vector *bytes)
{
    static const char *const endings[] = {"\n", "\r\n", "\r"};
    const char *const ending = endings[s->policy.line_ending - LITRYN_AUTHORED_EDIT_LINE_LF];
    const size_t width = sizeof("\\blankline") - 1;
    const size_t position = selection->source.start;
    const litryn_forward_targets *targets = &selection->owner->edits;
    litryn_authored_origin body;
    bool last = false;
    if (!repeats || repeats > LITRYN_LIVE_MAX_REPEATS ||
        post->kind != LITRYN_AUTHORED_EDIT_POST_BLANKLINE || !bare(selection, position) ||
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
        const size_t stride = edit->insert_length;
        litryn_result r = LITRYN_OK;
        for (unsigned i = 0; r == LITRYN_OK && i <= repeats; ++i)
        {
            r = litryn_vector_append(bytes, edit->insert, stride);
        }
        if (r != LITRYN_OK)
        {
            return r;
        }
        edit->insert = bytes->data;
        edit->insert_length = bytes->length;
        post->start += stride * repeats;
        s->run = (litryn_live_key_run){.stride = stride, .repeats = repeats};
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
        for (unsigned i = 0; i <= repeats; ++i)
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
                s->run.repeats = i;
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
