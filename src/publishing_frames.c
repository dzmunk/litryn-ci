/* Frame order is written frames, body ranges, then artwork instances.
 * A body borrows the id and paint binding of its current page. */
#include "publishing_internal.h"

size_t litryn_publish_frame_count(const litryn_publishing *m)
{
    return m->frames.length + m->generated_frame_count;
}

litryn_publishing_frame_view litryn_publishing_frame_at(const litryn_publishing *m, size_t index)
{
    const litryn_publishing_frame_view empty = {0};
    if (!m || index >= litryn_publish_frame_count(m))
    {
        return empty;
    }
    if (index < m->source_frame_count || index - m->source_frame_count >= m->generated_frame_count)
    {
        const size_t at = index < m->source_frame_count ? index : index - m->generated_frame_count;
        const litryn_publishing_frame *f = (const litryn_publishing_frame *)m->frames.data + at;
        return (litryn_publishing_frame_view){.definition = f,
                                              .id = f->own_id,
                                              .page_id = f->own_page_id,
                                              .page = f->own_page,
                                              .next = f->own_next,
                                              .rule_box = f->own_rule_box,
                                              .occurrence = f->own_occurrence,
                                              .paint = f->own_paint,
                                              .non_printing = f->own_non_printing};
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
    const litryn_publishing_layer *rows = m->layers.data;
    const litryn_publishing_layer *layer =
        placed.body_layer ? rows + (placed.body_layer - 1) : NULL;
    return (litryn_publishing_frame_view){
        .definition = f,
        .id = placed.id,
        .page_id = placed.id,
        .page = page,
        .next = occurrence == flow->occurrences ? SIZE_MAX : index + 1,
        .rule_box = p->opening == LITRYN_PUBLISHING_PAGE_BLANK ? 0 : flow->rule_box,
        .occurrence = occurrence,
        .paint = layer ? layer->paint : 0,
        .non_printing = layer && layer->non_printing};
}
