#include "typesetting_marks.h"
#include <string.h>

typedef litryn_shape_mark mark;
typedef litryn_shape_marks marks;
typedef litryn_shape_patch patch;

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
        { \
            return status_; \
        } \
    } while (0)

static litryn_block_metric measure(const void *entry)
{
    return (litryn_block_metric){.minimum = *(const size_t *)entry};
}

static size_t index_of(const marks *m, size_t i)
{
    return *(const size_t *)litryn_blocks_get(&m->order, i);
}

const litryn_shape_mark *litryn_shape_mark_at(const marks *m, size_t i)
{
    return (const mark *)m->slots.data + index_of(m, i);
}

litryn_result litryn_shape_marks_seal(marks *m)
{
    TRY(litryn_blocks_init(&m->order, m->slots.allocator, sizeof(size_t), measure));
    for (size_t i = 0; i < m->slots.length; ++i)
    {
        TRY(litryn_blocks_append(&m->order, &i));
    }
    return litryn_blocks_finish(&m->order);
}

/* Equal length replacements leave the entire index in place. Otherwise
 * keep the common slots in each change, omit its surplus, and assign
 * new slots from earlier holes before extending storage. Only read the
 * free list here. An abandoned patch cannot change its links. */
static litryn_result prepare_order(marks *m, const litryn_edit_range *changes, size_t count,
                                   patch *p)
{
    p->length = m->slots.length;
    p->free_slot = m->free_slot;
    const mark *slots = m->slots.data;
    size_t first = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_edit_range r = changes[k];
        const size_t old = r.end - r.start;
        if (old == r.length)
        {
            continue;
        }
        if (!p->order.entry_size)
        {
            TRY(litryn_blocks_init(&p->order, m->slots.allocator, sizeof(size_t), measure));
        }
        const size_t common = old < r.length ? old : r.length;
        TRY(litryn_blocks_share(&p->order, &m->order, first, r.start - first + common));
        first = r.end;
        for (size_t i = common; i < r.length; ++i)
        {
            size_t slot;
            if (p->free_slot)
            {
                slot = p->free_slot - 1;
                p->free_slot = slots[slot].start;
            }
            else
            {
                if (p->length == SIZE_MAX)
                {
                    return LITRYN_ERROR_LIMIT;
                }
                slot = p->length++;
            }
            TRY(litryn_blocks_append(&p->order, &slot));
        }
    }
    if (!p->order.entry_size)
    {
        return LITRYN_OK;
    }
    TRY(litryn_blocks_share(&p->order, &m->order, first, m->order.count - first));
    return litryn_vector_reserve(&m->slots, p->length);
}

static size_t width(const mark *m)
{
    return m->end - m->start;
}

/* Include probes which ended up unused. No two live marks refer to the
 * same signature span. Compact only if over half the bytes would be dead. */
litryn_result litryn_shape_prepare_marks(marks *m, const marks *made, const litryn_vector *replaced,
                                         const litryn_vector *runs, patch *p)
{
    if (made->signatures.length > SIZE_MAX - m->signatures.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t length = m->signatures.length + made->signatures.length;
    const litryn_edit_range *changes = runs->data;
    TRY(prepare_order(m, changes, runs->length, p));
    size_t live = m->signatures.length - m->garbage;
    for (size_t k = 0; k < runs->length; ++k)
    {
        for (size_t i = changes[k].start; i < changes[k].end; ++i)
        {
            live -= width(litryn_shape_mark_at(m, i));
        }
    }
    litryn_edit_walk walk = litryn_edit_walk_of(changes, runs->length);
    const litryn_shape_probe *x = replaced->data;
    for (size_t k = 0; k < replaced->length; ++k)
    {
        const size_t j = litryn_edit_walk_from(&walk, x[k].at);
        if (j >= m->order.count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        live -= width(litryn_shape_mark_at(m, j));
        live += width(&x[k].mark);
    }
    const mark *fresh = made->slots.data;
    for (size_t i = 0; i < made->slots.length; ++i)
    {
        live += width(&fresh[i]);
    }
    if (live > length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    p->garbage = length - live;
    if (p->garbage > length / 2)
    {
        TRY(litryn_vector_init(&p->compact, m->slots.allocator, 1, 1));
        TRY(litryn_vector_reserve_exact(&p->compact, live));
    }
    if (length <= m->signatures.capacity)
    {
        return LITRYN_OK;
    }
    return litryn_vector_reserve_exact(
        &m->signatures, length > SIZE_MAX - length / 64 ? length : length + length / 64);
}

static mark moved(mark m, size_t delta)
{
    m.start += delta;
    m.end += delta;
    if (m.form != SIZE_MAX)
    {
        m.form += delta;
    }
    return m;
}

static void compact(marks *m, litryn_vector *to)
{
    mark *slots = m->slots.data;
    for (size_t i = 0; i < m->order.count; ++i)
    {
        mark *at = &slots[index_of(m, i)];
        const size_t n = width(at);
        if (n)
        {
            memcpy((unsigned char *)to->data + to->length,
                   (const unsigned char *)m->signatures.data + at->start, n);
        }
        *at = moved(*at, to->length - at->start);
        to->length += n;
    }
    litryn_vector_destroy(&m->signatures);
    m->signatures = *to;
    *to = (litryn_vector){0};
    m->garbage = 0;
}

/* After the shaping join has committed, all writes are infallible. Drop
 * outgoing holds using the old order before installing the new one. */
void litryn_shape_apply_marks(marks *m, marks *made, const litryn_vector *replaced,
                              const litryn_vector *runs, patch *p)
{
    mark *slots = m->slots.data;
    m->free_slot = p->free_slot;
    const litryn_edit_range *changes = runs->data;
    for (size_t k = 0; k < runs->length; ++k)
    {
        const litryn_edit_range r = changes[k];
        for (size_t i = r.start; i < r.end; ++i)
        {
            const size_t slot = index_of(m, i);
            litryn_text_chunk_drop(slots[slot].chunk);
            if (i - r.start >= r.length)
            {
                slots[slot] = (mark){.start = m->free_slot};
                m->free_slot = slot + 1;
            }
        }
    }
    if (p->order.entry_size)
    {
        litryn_blocks_destroy(&m->order);
        m->order = p->order;
        p->order = (litryn_blocks){0};
    }
    m->slots.length = p->length;
    m->garbage = p->garbage;
    const size_t base = m->signatures.length;
    if (made->signatures.length)
    {
        memcpy((unsigned char *)m->signatures.data + base, made->signatures.data,
               made->signatures.length);
        m->signatures.length += made->signatures.length;
    }
    const mark *fresh = made->slots.data;
    size_t at = 0;
    size_t delta = 0;
    for (size_t k = 0; k < runs->length; ++k)
    {
        const litryn_edit_range r = changes[k];
        for (size_t i = 0; i < r.length; ++i)
        {
            slots[index_of(m, r.start + delta + i)] = moved(fresh[at++], base);
        }
        delta += r.length - (r.end - r.start);
    }
    made->slots.length = 0;
    const litryn_shape_probe *x = replaced->data;
    for (size_t k = 0; k < replaced->length; ++k)
    {
        mark *to = &slots[index_of(m, x[k].at)];
        litryn_text_chunk_hold(x[k].mark.chunk);
        litryn_text_chunk_drop(to->chunk);
        *to = moved(x[k].mark, base);
    }
    if (p->compact.element_size)
    {
        compact(m, &p->compact);
    }
}

void litryn_shape_patch_destroy(patch *p)
{
    litryn_blocks_destroy(&p->order);
    litryn_vector_destroy(&p->compact);
}

void litryn_shape_marks_destroy(marks *m)
{
    litryn_blocks_destroy(&m->order);
    litryn_vector_destroy(&m->signatures);
    const mark *slots = m->slots.data;
    for (size_t i = 0; i < m->slots.length; ++i)
    {
        litryn_text_chunk_drop(slots[i].chunk);
    }
    litryn_vector_destroy(&m->slots);
}
