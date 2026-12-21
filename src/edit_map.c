#include "edit_map.h"
#include <stdalign.h>

void litryn_edit_map_init(litryn_edit_map *m, litryn_allocator allocator)
{
    *m = (litryn_edit_map){.allocator = allocator};
}

void litryn_edit_map_clear(litryn_edit_map *m)
{
    m->known = m->failed = 0;
    for (size_t s = 0; s < LITRYN_EDIT_SPACES; ++s)
    {
        m->space[s].count = 0;
    }
}

void litryn_edit_map_destroy(litryn_edit_map *m)
{
    if (!m)
    {
        return;
    }
    for (size_t s = 0; s < LITRYN_EDIT_SPACES; ++s)
    {
        litryn_edit_runs *r = &m->space[s];
        litryn_deallocate(m->allocator, r->range, r->capacity * sizeof(*r->range),
                          alignof(litryn_edit_range));
        litryn_deallocate(m->allocator, r->moved, r->capacity * sizeof(*r->moved), alignof(size_t));
    }
    *m = (litryn_edit_map){0};
}

/* Room for one more run: the storage doubled. */
static litryn_result grow(litryn_allocator allocator, litryn_edit_runs *r)
{
    if (r->count < r->capacity)
    {
        return LITRYN_OK;
    }
    const size_t capacity = r->capacity ? 2 * r->capacity : 4;
    if (capacity < r->capacity || capacity > SIZE_MAX / sizeof(litryn_edit_range))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    void *range = NULL;
    void *moved = NULL;
    litryn_result status = litryn_allocate(allocator, capacity * sizeof(*r->range),
                                           alignof(litryn_edit_range), &range);
    if (status == LITRYN_OK)
    {
        status = litryn_allocate(allocator, capacity * sizeof(*r->moved), alignof(size_t), &moved);
    }
    if (status != LITRYN_OK)
    {
        litryn_deallocate(allocator, range, capacity * sizeof(*r->range),
                          alignof(litryn_edit_range));
        return status;
    }
    litryn_edit_range *ranges = range;
    size_t *moves = moved;
    for (size_t k = 0; k < r->count; ++k)
    {
        ranges[k] = r->range[k];
        moves[k] = r->moved[k];
    }
    litryn_deallocate(allocator, r->range, r->capacity * sizeof(*r->range),
                      alignof(litryn_edit_range));
    litryn_deallocate(allocator, r->moved, r->capacity * sizeof(*r->moved), alignof(size_t));
    r->range = ranges;
    r->moved = moves;
    r->capacity = capacity;
    return LITRYN_OK;
}

litryn_result litryn_edit_map_state(litryn_edit_map *m, litryn_edit_space s, size_t start,
                                    size_t end, size_t length)
{
    const unsigned bit = 1u << s;
    litryn_edit_runs *r = &m->space[s];
    const size_t k = r->count;
    if ((m->failed & bit) || end < start || (k && start < r->range[k - 1].end))
    {
        m->failed |= bit;
        m->known &= ~bit;
        return LITRYN_OK;
    }
    const litryn_result status = grow(m->allocator, r);
    if (status != LITRYN_OK)
    {
        m->failed |= bit;
        m->known &= ~bit;
        return status;
    }
    /* Modular: exact either way. */
    const litryn_edit_range *last = k ? &r->range[k - 1] : NULL;
    r->moved[k] = last ? r->moved[k - 1] + (last->length - (last->end - last->start)) : 0;
    r->range[k] = (litryn_edit_range){start, end, length};
    r->count = k + 1;
    m->known |= bit;
    return LITRYN_OK;
}

size_t litryn_edit_map_past(const litryn_edit_map *m, litryn_edit_space s, size_t at)
{
    size_t count = 0;
    const litryn_edit_range *run = litryn_edit_map_runs(m, s, &count);
    /* Ends do not decrease: the runs ending at or before `at` are [0, lo). */
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (run[mid].end <= at)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return at + litryn_edit_map_moved(m, s, lo); /* Modular. */
}

size_t litryn_edit_map_last(const litryn_edit_map *m, litryn_edit_space s, size_t now)
{
    if (!m || !(m->known & (1u << s)))
    {
        return now;
    }
    const litryn_edit_index index = litryn_edit_map_index(m, s);
    return litryn_edit_index_last(&index, now, NULL);
}

litryn_result litryn_edit_index_build(const litryn_edit_range *range, size_t count, size_t before,
                                      size_t after, size_t *offsets, litryn_edit_index *out,
                                      size_t *kept)
{
    if (!out || !kept || (count && (!range || !offsets)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t old = 0;
    size_t now = 0;
    size_t unchanged = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_edit_range r = range[i];
        if (r.start < old || r.end < r.start || r.end > before || r.start - old > after - now)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        offsets[i] = now - old; /* Modular, including after a deletion. */
        unchanged += r.start - old;
        now += r.start - old;
        if (r.length > after - now)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        now += r.length;
        old = r.end;
    }
    if (before - old != after - now)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *kept = unchanged + (before - old);
    *out = (litryn_edit_index){range, offsets, count};
    return LITRYN_OK;
}

size_t litryn_edit_index_last(const litryn_edit_index *r, size_t now, size_t *changed)
{
    const litryn_edit_range *run = r->range;
    const size_t *moved = r->moved;
    const size_t count = r->count;
    /* Where each run stands now does not decrease: those standing at or before `now` are
     * [0, lo). */
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (run[mid].start + moved[mid] <= now) /* Modular: exact. */
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo && now < run[lo - 1].start + moved[lo - 1] + run[lo - 1].length)
    {
        if (changed)
        {
            *changed = lo - 1;
        }
        return SIZE_MAX;
    }
    return now - litryn_edit_index_moved(r, lo);
}

void litryn_edit_lineage_destroy(litryn_allocator a, litryn_edit_lineage *lineage)
{
    litryn_deallocate(a, lineage->ranges, lineage->count * sizeof(*lineage->ranges),
                      alignof(litryn_edit_range));
    *lineage = (litryn_edit_lineage){0};
}

litryn_result litryn_edit_successor(litryn_allocator a, const litryn_edit_source *source,
                                    const litryn_edit_lineage *previous, size_t was, size_t now,
                                    litryn_edit_lineage *out)
{
    *out = (litryn_edit_lineage){.stamp = source->stamp};
    if (!source->stamp || !source->from || !source->change || !source->count || !previous ||
        !previous->stamp)
    {
        return LITRYN_OK;
    }
    const bool direct = source->from == previous->stamp;
    if (!direct && source->from != previous->from)
    {
        return LITRYN_OK;
    }
    const size_t count = direct ? was : previous->before;
    if (source->count > SIZE_MAX / sizeof(litryn_edit_range))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_edit_range *ranges = NULL;
    const size_t bytes = source->count * sizeof(*ranges);
    const litryn_result result =
        litryn_allocate(a, bytes, alignof(litryn_edit_range), (void **)&ranges);
    if (result != LITRYN_OK)
    {
        return result;
    }
    size_t first = 0;
    size_t left = now;
    for (size_t i = 0; i < source->count; ++i)
    {
        const litryn_edit_range r = source->change(source->ranges, i);
        if (r.start < first || (i && r.start == first) || r.start > r.end || r.end > count ||
            r.start - first > left || r.length > left - (r.start - first))
        {
            litryn_deallocate(a, ranges, bytes, alignof(litryn_edit_range));
            return LITRYN_OK;
        }
        ranges[i] = r;
        left -= r.start - first + r.length;
        first = r.end;
    }
    if (count - first != left)
    {
        litryn_deallocate(a, ranges, bytes, alignof(litryn_edit_range));
        return LITRYN_OK;
    }
    out->from = source->from;
    out->before = count;
    out->count = source->count;
    out->ranges = ranges;
    return LITRYN_OK;
}

/* Merge connected replacements in the common numbering. At their two
 * ends each walk gives the displacement into its own successor. */
bool litryn_edit_between(litryn_edit_walk *from, litryn_edit_walk *to, litryn_edit_range *out)
{
    size_t start = 0;
    size_t end = 0;
    const size_t was = from->moved;
    const size_t now = to->moved;
    bool any = false;
    while (from->k < from->count || to->k < to->count)
    {
        litryn_edit_walk *walk =
            to->k == to->count ||
                    (from->k < from->count && from->runs[from->k].start <= to->runs[to->k].start)
                ? from
                : to;
        const litryn_edit_range r = walk->runs[walk->k];
        if (any && r.start > end)
        {
            break;
        }
        if (!any)
        {
            start = r.start;
            any = true;
        }
        if (r.end > end)
        {
            end = r.end;
        }
        walk->moved += r.length - (r.end - r.start);
        ++walk->k;
    }
    if (any)
    {
        *out =
            (litryn_edit_range){start + was, end + from->moved, (end + to->moved) - (start + now)};
    }
    return any;
}
