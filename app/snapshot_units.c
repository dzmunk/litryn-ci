#include "snapshot_units.h"

void litryn_snapshot_written_hold(litryn_snapshot_written *s)
{
    ++s->references;
}

void litryn_snapshot_written_drop(litryn_snapshot_written *s)
{
    if (s && !--s->references)
    {
        litryn_section_segment *const *held = s->segments.data;
        for (size_t i = 0; i < s->segments.length; ++i)
        {
            litryn_section_segment_drop(held[i]);
        }
        litryn_vector_destroy(&s->segments);
        litryn_vector_destroy(&s->ends);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_snapshot_written));
    }
}

typedef struct row_output
{
    const litryn_snapshot_written *last;
    litryn_snapshot_written *next;
    litryn_snapshot_row_fn write;
    void *user;
    size_t limit, length;
    litryn_stage_count *work;
} row_output;

/* A block spanning a change. Only the changed rows are written. Entries
 * borrowed from neighbouring blocks keep their units, even across a cut. */
static litryn_result combine(row_output *o, size_t first, const litryn_row_slice *parts,
                             size_t count, litryn_section_segment **out)
{
    litryn_section_entry entries[LITRYN_BLOCK_CAPACITY];
    size_t n = 0;
    litryn_result s = LITRYN_OK;
    for (size_t i = 0; s == LITRYN_OK && i < count; ++i)
    {
        const litryn_row_slice p = parts[i];
        if (p.block != SIZE_MAX)
        {
            const litryn_section_segment *before = o->last->list.segments[p.block];
            for (size_t j = 0; j < p.count; ++j)
            {
                entries[n] = before->entries[p.first + j];
                litryn_section_unit_hold(entries[n++].unit);
            }
            if (o->work)
            {
                o->work->copied = litryn_stage_sum(o->work->copied, p.count);
            }
            continue;
        }
        for (size_t j = 0; s == LITRYN_OK && j < p.count; ++j)
        {
            litryn_section_unit *unit = NULL;
            s = o->write(o->user, first + n, &unit);
            if (s == LITRYN_OK)
            {
                entries[n++] =
                    (litryn_section_entry){.unit = unit, .length = unit->length, .kind = 3};
            }
        }
    }
    if (s == LITRYN_OK && !n)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (s == LITRYN_OK)
    {
        s = litryn_section_segment_create(o->next->allocator, entries, n, NULL, 0, out);
        if (o->work)
        {
            o->work->encoded = litryn_stage_sum(o->work->encoded, n);
        }
    }
    for (size_t i = 0; i < n; ++i)
    {
        litryn_section_unit_drop(entries[i].unit);
    }
    return s;
}

static litryn_result write_block(void *user, size_t first, size_t end,
                                 const litryn_row_slice *parts, size_t count)
{
    row_output *o = user;
    if (o->work)
    {
        o->work->walked = litryn_stage_sum(o->work->walked, 1);
    }
    const litryn_row_slice p = parts[0];
    litryn_section_segment *segment = NULL;
    if (count == 1 && p.block != SIZE_MAX && !p.first &&
        p.count == o->last->list.segments[p.block]->count)
    {
        segment = o->last->list.segments[p.block];
        litryn_section_segment_hold(segment);
    }
    else
    {
        const litryn_result s = combine(o, first, parts, count, &segment);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    litryn_result s = segment->length > o->limit - o->length
                          ? LITRYN_ERROR_LIMIT
                          : litryn_vector_append(&o->next->ends, &end, 1);
    if (s == LITRYN_OK)
    {
        s = litryn_vector_append(&o->next->segments, &segment, 1);
    }
    if (s == LITRYN_OK)
    {
        o->length += segment->length;
    }
    else
    {
        litryn_section_segment_drop(segment);
    }
    return s;
}

litryn_result litryn_snapshot_write_rows(litryn_allocator a, const litryn_rows *rows,
                                         const litryn_snapshot_written *last,
                                         const litryn_vector *remade, litryn_snapshot_row_fn write,
                                         void *user, size_t limit, litryn_stage_count *work,
                                         litryn_snapshot_written **out)
{
    *out = NULL;
    if ((last != NULL) != (remade != NULL) ||
        (remade && remade->element_size != sizeof(litryn_edit_range)) || !write)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_snapshot_written *next = NULL;
    litryn_result s =
        litryn_allocate(a, sizeof(*next), _Alignof(litryn_snapshot_written), (void **)&next);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *next = (litryn_snapshot_written){.allocator = a, .references = 1};
    s = litryn_vector_init(&next->segments, a, sizeof(litryn_section_segment *),
                           _Alignof(litryn_section_segment *));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&next->ends, a, sizeof(size_t), _Alignof(size_t));
    }
    row_output state = {
        .last = last, .next = next, .write = write, .user = user, .limit = limit, .work = work};
    if (s == LITRYN_OK)
    {
        /* Projection validates each previous block and visits each new block. */
        if (work && last)
        {
            work->walked = litryn_stage_sum(work->walked, last->ends.length);
        }
        s = litryn_rows_project(rows, last ? last->ends.data : NULL, last ? last->ends.length : 0,
                                remade ? remade->data : NULL, remade ? remade->length : 0,
                                write_block, &state);
    }
    if (s != LITRYN_OK)
    {
        litryn_snapshot_written_drop(next);
        return s;
    }
    next->list = litryn_section_list_of(&next->segments, state.length);
    *out = next;
    return LITRYN_OK;
}
