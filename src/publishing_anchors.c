/* Wrapped objects from composition, in their original order with a page index. */
#include "litryn/vector.h"
#include "publishing_internal.h"
#include <stdlib.h>

static int anchor_order(const void *left, const void *right)
{
    const litryn_publishing_anchor_entry *a = left;
    const litryn_publishing_anchor_entry *b = right;
    if (a->page != b->page)
    {
        return a->page < b->page ? -1 : 1;
    }
    return (a->row > b->row) - (a->row < b->row);
}

/* Follow the written thread. The generated tail is contiguous and ends with
 * its flow, even where an inserted page interrupts the page numbers. */
static litryn_result anchor_frame(collector *c, size_t frame, size_t link, size_t *out)
{
    const litryn_publishing *m = c->model;
    while (link && frame < litryn_publish_frame_count(m))
    {
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_VISITS, 1));
        const litryn_publishing_frame_view located = litryn_publishing_frame_at(m, frame);
        const litryn_publishing_frame *f = located.definition;
        if (f->generated)
        {
            if (f->sequence >= m->sequences.length)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_publishing_sequence *flows = m->sequences.data;
            const unsigned total = flows[f->sequence].occurrences;
            if (!located.occurrence || located.occurrence > total ||
                total - located.occurrence >= litryn_publish_frame_count(m) - frame)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            frame = link <= total - located.occurrence ? frame + link : SIZE_MAX;
            break;
        }
        frame = located.next;
        --link;
    }
    *out = frame;
    return LITRYN_OK;
}

litryn_result litryn_publish_anchor_wraps(collector *c)
{
    const litryn_publishing_occurrences *o = c->occurrences;
    litryn_publishing *m = c->model;
    const litryn_publishing_story *stories = m->stories.data;
    for (size_t k = 0; o && o->anchor_wraps && k < o->anchor_wrap_count; ++k)
    {
        litryn_publishing_anchor_wrap at = o->anchor_wraps[k];
        if (at.story >= m->single_story_count || !at.wrap.kind)
        {
            continue;
        }
        size_t frame = SIZE_MAX;
        TRY(anchor_frame(c, stories[at.story].first_frame, at.link, &frame));
        const bool stands = frame < litryn_publish_frame_count(m);
        at.page = stands ? litryn_publishing_frame_at(m, frame).page : SIZE_MAX;
        if (stands && litryn_publishing_page_definition_at(m, at.page)->side != at.side)
        {
            at.page = SIZE_MAX;
        }
        at.frame = at.page != SIZE_MAX ? frame : SIZE_MAX;
        TRY(litryn_flow_charge(&c->budget, LITRYN_FLOW_LIMIT_RECORDS, 2));
        if (at.page != SIZE_MAX)
        {
            const litryn_publishing_anchor_entry entry = {.page = at.page,
                                                          .row = m->anchor_wraps.length};
            TRY(litryn_vector_push(&m->anchor_pages, &entry, sizeof(entry)));
        }
        TRY(litryn_vector_push(&m->anchor_wraps, &at, sizeof(at)));
    }
    if (m->anchor_pages.length > 1)
    {
        qsort(m->anchor_pages.data, m->anchor_pages.length, sizeof(litryn_publishing_anchor_entry),
              anchor_order);
    }
    return LITRYN_OK;
}

litryn_publishing_anchor_range litryn_publishing_page_anchors(const litryn_publishing *m,
                                                              size_t page)
{
    const litryn_publishing_anchor_entry *entries = m->anchor_pages.data;
    const size_t count = m->anchor_pages.length;
    size_t first = 0;
    size_t end = count;
    while (first < end)
    {
        const size_t mid = first + (end - first) / 2;
        if (entries[mid].page < page)
        {
            first = mid + 1;
        }
        else
        {
            end = mid;
        }
    }
    while (end < count && entries[end].page == page)
    {
        ++end;
    }
    return (litryn_publishing_anchor_range){.entries = first < end ? entries + first : NULL,
                                            .count = end - first,
                                            .next = end < count ? entries[end].page : SIZE_MAX};
}
