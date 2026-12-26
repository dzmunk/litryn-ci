#include "edit_map.h"
#include <stdalign.h>
#include <string.h>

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

void litryn_edit_map_settle(litryn_edit_map *m)
{
    m->known = ((1u << LITRYN_EDIT_SPACES) - 1) & ~m->failed;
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

/* Where each run stands now does not decrease. */
size_t litryn_edit_index_standing(const litryn_edit_index *r, size_t now)
{
    size_t lo = 0;
    size_t hi = r->count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (r->range[mid].start + r->moved[mid] <= now) /* Modular: exact. */
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

size_t litryn_edit_index_last(const litryn_edit_index *r, size_t now, size_t *changed)
{
    const litryn_edit_range *run = r->range;
    const size_t *moved = r->moved;
    const size_t lo = litryn_edit_index_standing(r, now);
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

void litryn_edit_index_places(const litryn_edit_index *r, size_t now, size_t places[2])
{
    size_t k = 0;
    places[0] = litryn_edit_index_last(r, now, &k);
    places[1] = SIZE_MAX;
    if (places[0] == SIZE_MAX)
    {
        const litryn_edit_range *run = &r->range[k];
        const size_t at = now - (run->start + r->moved[k]); /* Modular: exact. */
        const size_t left = run->length - at;
        const size_t replaced = run->end - run->start;
        places[0] = at < replaced ? run->start + at : SIZE_MAX;
        places[1] = left <= replaced ? run->end - left : SIZE_MAX;
    }
}

bool litryn_edit_index_meets(const litryn_edit_index *r, size_t from, size_t to)
{
    /* The last run beginning before `to` ends last of those that do. */
    const size_t k = from < to ? litryn_edit_index_standing(r, to - 1) : 0;
    if (!k)
    {
        return false;
    }
    const size_t start = r->range[k - 1].start + r->moved[k - 1]; /* Modular: exact. */
    return start > from || start + r->range[k - 1].length > from;
}

litryn_result litryn_edit_list_init(litryn_edit_list *l, litryn_allocator allocator)
{
    *l = (litryn_edit_list){0};
    const litryn_result s = litryn_vector_init(&l->ranges, allocator, sizeof(litryn_edit_range),
                                               alignof(litryn_edit_range));
    return s == LITRYN_OK
               ? litryn_vector_init(&l->moved, allocator, sizeof(size_t), alignof(size_t))
               : s;
}

void litryn_edit_list_destroy(litryn_edit_list *l)
{
    litryn_vector_destroy(&l->ranges);
    litryn_vector_destroy(&l->moved);
}

litryn_result litryn_edit_list_settle(litryn_edit_list *l, size_t was, size_t now,
                                      litryn_edit_index *out)
{
    static const size_t none = 0;
    const size_t count = l->ranges.length;
    size_t kept;
    l->moved.length = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_result s = litryn_vector_append(&l->moved, &none, 1);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return litryn_edit_index_build(l->ranges.data, count, was, now, l->moved.data, out, &kept);
}

litryn_result litryn_stretch_list_init(litryn_stretch_list *l, litryn_allocator allocator)
{
    *l = (litryn_stretch_list){0};
    const litryn_result s = litryn_edit_list_init(&l->paragraphs, allocator);
    return s == LITRYN_OK ? litryn_edit_list_init(&l->lines, allocator) : s;
}

void litryn_stretch_list_clear(litryn_stretch_list *l)
{
    l->paragraphs.ranges.length = l->paragraphs.moved.length = 0;
    l->lines.ranges.length = l->lines.moved.length = 0;
}

void litryn_stretch_list_destroy(litryn_stretch_list *l)
{
    litryn_edit_list_destroy(&l->paragraphs);
    litryn_edit_list_destroy(&l->lines);
}

litryn_result litryn_stretch_list_add(litryn_stretch_list *l, litryn_edit_range paragraphs,
                                      litryn_edit_range lines)
{
    const litryn_result s = litryn_vector_append(&l->paragraphs.ranges, &paragraphs, 1);
    return s == LITRYN_OK ? litryn_vector_append(&l->lines.ranges, &lines, 1) : s;
}

litryn_result litryn_stretch_list_settle(litryn_stretch_list *l, const size_t was[2],
                                         const size_t now[2], litryn_paragraph_stretches *out)
{
    const litryn_result s =
        litryn_edit_list_settle(&l->paragraphs, was[0], now[0], &out->paragraphs);
    return s == LITRYN_OK ? litryn_edit_list_settle(&l->lines, was[1], now[1], &out->lines) : s;
}

litryn_result litryn_edit_lineage_copy(litryn_allocator a, const litryn_edit_lineage *lineage,
                                       litryn_edit_lineage *out)
{
    *out = *lineage;
    out->ranges = NULL;
    if (!lineage->count)
    {
        return LITRYN_OK;
    }
    const size_t bytes = lineage->count * sizeof(*lineage->ranges);
    const litryn_result result =
        litryn_allocate(a, bytes, alignof(litryn_edit_range), (void **)&out->ranges);
    if (result != LITRYN_OK)
    {
        *out = (litryn_edit_lineage){0};
        return result;
    }
    memcpy(out->ranges, lineage->ranges, bytes);
    return LITRYN_OK;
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

litryn_result litryn_edit_ranges_follow(litryn_vector *ranges, const litryn_edit_range *next,
                                        size_t count)
{
    /* From the numbering between them one edit leads back and the other on: the change is what
     * lies between the two. */
    litryn_vector back;
    litryn_vector out;
    litryn_result s = litryn_vector_init(&back, ranges->allocator, sizeof(litryn_edit_range),
                                         alignof(litryn_edit_range));
    s = s == LITRYN_OK ? litryn_vector_init(&out, ranges->allocator, sizeof(litryn_edit_range),
                                            alignof(litryn_edit_range))
                       : s;
    if (s != LITRYN_OK)
    {
        return s;
    }
    const litryn_edit_range *first = ranges->data;
    size_t moved = 0;
    for (size_t i = 0; s == LITRYN_OK && i < ranges->length; ++i)
    {
        const size_t start = first[i].start + moved;
        const litryn_edit_range undone = {.start = start,
                                          .end = start + first[i].length,
                                          .length = first[i].end - first[i].start};
        moved += undone.end - start - undone.length;
        s = litryn_vector_append(&back, &undone, 1);
    }
    litryn_edit_walk from = litryn_edit_walk_of(back.data, back.length);
    litryn_edit_walk to = litryn_edit_walk_of(next, count);
    litryn_edit_range one;
    while (s == LITRYN_OK && litryn_edit_between(&from, &to, &one))
    {
        s = litryn_vector_append(&out, &one, 1);
    }
    litryn_vector_destroy(&back);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&out);
        return s;
    }
    litryn_vector_destroy(ranges);
    *ranges = out;
    return LITRYN_OK;
}
