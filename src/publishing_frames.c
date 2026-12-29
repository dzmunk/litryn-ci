/* Frames and stories by their numbers: written frames, body ranges, then the copies of repeated
 * texts; single stories, then those copies. A body borrows the id and paint binding of its current
 * page, a copy all but its place from the row of its text. */
#include "publishing_internal.h"
#include <string.h>

size_t litryn_publish_frame_count(const litryn_publishing *m)
{
    return m->stand ? m->stand->frames.count
                    : m->source_frame_count + m->generated_frame_count + m->copy_count;
}

size_t litryn_publish_story_count(const litryn_publishing *m)
{
    return m->stand ? m->stories.length : m->single_story_count + m->copy_count;
}

litryn_publishing_copy litryn_publishing_copy_at(const litryn_publishing *m, size_t copy)
{
    if (!m || m->stand || copy >= m->copy_count)
    {
        return (litryn_publishing_copy){.page = SIZE_MAX, .story = SIZE_MAX, .frame = SIZE_MAX};
    }
    const litryn_publishing_copy_run *runs = m->copy_runs.data;
    size_t lo = 0;
    size_t hi = m->copy_runs.length;
    while (lo + 1 < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (runs[mid].copy <= copy)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_publishing_copy_run *run = runs + lo;
    const size_t cycle = (copy - run->copy) / run->instances;
    const litryn_publishing_instance *text = (const litryn_publishing_instance *)m->instances.data +
                                             run->instance +
                                             ((copy - run->copy) - cycle * run->instances);
    return (litryn_publishing_copy){.text = text,
                                    .page = text->page + cycle * run->period,
                                    .story = m->single_story_count + copy,
                                    .frame =
                                        m->source_frame_count + m->generated_frame_count + copy};
}

litryn_publishing_story_view litryn_publishing_story_at(const litryn_publishing *m, size_t story)
{
    if (!m || story >= litryn_publish_story_count(m))
    {
        return (litryn_publishing_story_view){.first_frame = SIZE_MAX};
    }
    const litryn_publishing_story *rows = m->stories.data;
    if (m->stand)
    {
        /* The local view has one story. A copy stands on its first page,
         * in its first frame, and keeps its name in the parent. */
        const litryn_publishing_story_view from =
            litryn_publishing_story_at(m->borrowed, m->stand_story);
        return (litryn_publishing_story_view){.definition = rows,
                                              .id = from.id,
                                              .columns = &rows->own_columns,
                                              .first_frame = rows->first_frame,
                                              .copy = {.text = from.copy.text}};
    }
    const litryn_publishing_copy copy =
        story < m->single_story_count ? (litryn_publishing_copy){0}
                                      : litryn_publishing_copy_at(m, story - m->single_story_count);
    const size_t written = copy.text ? copy.text->resolved.story : story;
    return (litryn_publishing_story_view){
        .definition = rows + written,
        .written = written,
        .columns = copy.text ? &copy.text->columns : &rows[written].own_columns,
        .id = copy.text ? copy.text->suffix : rows[written].id,
        .first_frame = copy.text ? copy.frame : rows[written].first_frame,
        .copy = copy};
}

litryn_result litryn_publishing_story_id(const litryn_publishing *m, size_t story,
                                         litryn_spelling *out)
{
    const litryn_publishing_story_view at = litryn_publishing_story_at(m, story);
    if (!at.definition || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (at.copy.text)
    {
        TRY(litryn_spelling_add(out, "@"));
        TRY(litryn_spelling_add(out, litryn_publishing_page_at(m, at.copy.page).id));
    }
    return litryn_spelling_add(out, at.id);
}

size_t litryn_publishing_story_named(const litryn_publishing *m, const char *id, size_t length)
{
    const size_t count = m && id ? litryn_publish_story_count(m) : 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_publishing_story_view at = litryn_publishing_story_at(m, i);
        if (!at.id)
        {
            continue;
        }
        size_t prefix = 0;
        if (at.copy.text)
        {
            if (!length || *id != '@')
            {
                continue;
            }
            const char *page = litryn_publishing_page_at(m, at.copy.page).id;
            if (!page)
            {
                continue;
            }
            const size_t head = strlen(page);
            if (head >= length || memcmp(id + 1, page, head))
            {
                continue;
            }
            prefix = head + 1;
        }
        if (length - prefix == strlen(at.id) && !memcmp(id + prefix, at.id, length - prefix))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

litryn_publishing_frame_view litryn_publishing_frame_at(const litryn_publishing *m, size_t index)
{
    const litryn_publishing_frame_view empty = {0};
    if (!m || index >= litryn_publish_frame_count(m))
    {
        return empty;
    }
    const litryn_publishing_frame *rows = m->frames.data;
    if (index < m->source_frame_count)
    {
        const litryn_publishing_frame *f = rows + index;
        return (litryn_publishing_frame_view){.definition = f,
                                              .id = f->own_id,
                                              .page = f->own_page,
                                              .story = f->story,
                                              .next = f->own_next,
                                              .rule_box = f->own_rule_box,
                                              .occurrence = f->own_occurrence,
                                              .paint = f->own_paint,
                                              .non_printing = f->own_non_printing};
    }
    if (index - m->source_frame_count >= m->generated_frame_count)
    {
        const litryn_publishing_copy copy =
            litryn_publishing_copy_at(m, index - m->source_frame_count - m->generated_frame_count);
        if (!copy.text)
        {
            return empty;
        }
        const litryn_publishing_instance *instances = m->instances.data;
        const litryn_publishing_frame *f = rows + m->source_frame_count + (copy.text - instances);
        return (litryn_publishing_frame_view){.definition = f,
                                              .id = f->own_id,
                                              .page = copy.page,
                                              .story = copy.story,
                                              .next = SIZE_MAX,
                                              .paint = f->own_paint,
                                              .non_printing = f->own_non_printing};
    }
    if (m->stand)
    {
        return litryn_publish_text_frame(m, index);
    }
    /* The samples of a flow have the same first frame. Seek the last,
     * then pick the physical side after all page insertions. */
    const litryn_publishing_frame *bodies = m->body_frames.data;
    const litryn_publishing_sequence *flows = m->sequences.data;
    size_t lo = 0;
    size_t hi = m->body_frames.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (flows[bodies[mid].sequence].first_frame <= index)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return empty;
    }
    const litryn_publishing_frame *f = bodies + lo - 1;
    const litryn_publishing_sequence *flow = flows + f->sequence;
    const size_t offset = index - flow->first_frame;
    if (offset >= flow->occurrences)
    {
        return empty;
    }
    const unsigned occurrence = (unsigned)offset + 1;
    const size_t page = litryn_publish_occurrence_page(m, f->sequence, occurrence);
    const litryn_publishing_page_view placed = litryn_publishing_page_at(m, page);
    const litryn_publishing_page *p = placed.definition;
    if (p->side != litryn_publish_page_side(m, f->own_page))
    {
        if (lo < 2 || f[-1].sequence != f->sequence ||
            litryn_publish_page_side(m, f[-1].own_page) != p->side)
        {
            return empty;
        }
        --f;
    }
    const litryn_publishing_layer *layers = m->layers.data;
    const litryn_publishing_layer *layer =
        placed.body_layer ? layers + (placed.body_layer - 1) : NULL;
    return (litryn_publishing_frame_view){
        .definition = f,
        .id = placed.id,
        .page = page,
        .story = f->story,
        .next = occurrence == flow->occurrences ? SIZE_MAX : index + 1,
        .rule_box = p->opening == LITRYN_PUBLISHING_PAGE_BLANK ? 0 : flow->rule_box,
        .occurrence = occurrence,
        .paint = layer ? layer->paint : 0,
        .non_printing = layer && layer->non_printing};
}
