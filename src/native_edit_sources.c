#include "native_edit_sources.h"

/* Closed source interval. A full walk reads every source without consulting bounds. */
litryn_native_stop_cursor litryn_native_stops_in(const litryn_native_stop_search *q, size_t from,
                                                 size_t to)
{
    const litryn_native_edit_capture *v = q->capture;
    litryn_native_stop_cursor c = {
        .reader = {.capture = v}, .work = q->work, .from = from, .to = to};
    size_t count = 0;
    (void)litryn_native_edit_segments(v->geometry, &count);
    const litryn_native_edit_reach *const reach = litryn_native_edit_reaches(v->geometry);
    if (q->full)
    {
        c.end = v->stop_count;
        c.segment = count;
    }
    else
    {
        size_t hi = count;
        while (c.segment < hi)
        {
            const size_t mid = c.segment + (hi - c.segment) / 2;
            if (c.work)
            {
                ++c.work->relocation_segments;
            }
            if (reach[mid].end < from)
            {
                c.segment = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
    }
    return c;
}

/* Return the next source in capture order. The base of a slice can move through zero.
 * Subtraction from that base tests the modular interval without adding its length. */
bool litryn_native_stop_next(litryn_native_stop_cursor *c, litryn_result *status, size_t *stop,
                             litryn_native_edit_source *source)
{
    const litryn_native_edit_capture *v = c->reader.capture;
    size_t count = 0;
    const litryn_native_edit_segment *g = litryn_native_edit_segments(v->geometry, &count);
    const litryn_native_edit_reach *const reach = litryn_native_edit_reaches(v->geometry);
    while (*status == LITRYN_OK)
    {
        if (c->next < c->end)
        {
            if (c->work)
            {
                ++c->work->relocation_stops;
            }
            *stop = c->next++;
            *status = litryn_native_edit_source_read(&c->reader, *stop, source);
            if (*status == LITRYN_OK && source->position != SIZE_MAX &&
                source->position >= c->from && source->position <= c->to)
            {
                return true;
            }
            continue;
        }
        if (c->segment == count)
        {
            break;
        }
        const size_t k = c->segment++;
        if (c->work)
        {
            ++c->work->relocation_segments;
        }
        if (reach[k].start > c->to)
        {
            break;
        }
        /* Intersecting intervals contain at least one of the two starts. */
        if (c->from - g[k].source <= g[k].chunk->reach ||
            (g[k].source >= c->from && g[k].source <= c->to))
        {
            c->next = 2 * g[k].first_cell;
            c->end = c->next + 2 * g[k].count;
        }
    }
    return false;
}
