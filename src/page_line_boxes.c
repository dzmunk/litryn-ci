#include "page_line_boxes.h"
#include <stdint.h>

/* One allocation: this header, then the boxes. */
struct litryn_page_line_boxes
{
    litryn_allocator allocator;
    size_t references, count;
    litryn_line_box boxes[];
};

size_t litryn_page_line_boxes_bytes(size_t n)
{
    return n > (SIZE_MAX - sizeof(litryn_page_line_boxes)) / sizeof(litryn_line_box)
               ? SIZE_MAX
               : sizeof(litryn_page_line_boxes) + n * sizeof(litryn_line_box);
}

litryn_result litryn_page_line_boxes_make(litryn_allocator a, const litryn_line_box *boxes,
                                          size_t n, litryn_page_lines *lines)
{
    const size_t bytes = litryn_page_line_boxes_bytes(n);
    if (!boxes || !n || !lines || bytes == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t order = SIZE_MAX;
    size_t frame = SIZE_MAX;
    for (size_t i = 0; i < n; ++i)
    {
        order = boxes[i].order < order ? boxes[i].order : order;
        frame = boxes[i].frame < frame ? boxes[i].frame : frame;
    }
    litryn_page_line_boxes *c = NULL;
    const litryn_result r =
        litryn_allocate(a, bytes, _Alignof(litryn_page_line_boxes), (void **)&c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *c = (litryn_page_line_boxes){.allocator = a, .references = 1, .count = n};
    for (size_t i = 0; i < n; ++i)
    {
        litryn_line_box b = boxes[i];
        b.page = 0;
        b.order -= order;
        b.frame -= frame;
        c->boxes[i] = b;
    }
    *lines = (litryn_page_lines){
        .chunk = c, .boxes = c->boxes, .count = n, .order = order, .frame = frame};
    return LITRYN_OK;
}

litryn_result litryn_page_line_boxes_create(litryn_allocator a, size_t n,
                                            const litryn_page_line_boxes **chunk,
                                            litryn_line_box **boxes)
{
    const size_t bytes = litryn_page_line_boxes_bytes(n);
    if (!n || !chunk || !boxes || bytes == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_page_line_boxes *c = NULL;
    const litryn_result r =
        litryn_allocate(a, bytes, _Alignof(litryn_page_line_boxes), (void **)&c);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *c = (litryn_page_line_boxes){.allocator = a, .references = 1, .count = n};
    *chunk = c;
    *boxes = c->boxes;
    return LITRYN_OK;
}

void litryn_page_line_boxes_hold(const litryn_page_line_boxes *c)
{
    /* Only the count changes after a chunk is built. */
    ++((litryn_page_line_boxes *)(void *)c)->references;
}

void litryn_page_line_boxes_drop(const litryn_page_line_boxes *c)
{
    if (c)
    {
        litryn_page_line_boxes *m = (litryn_page_line_boxes *)(void *)c;
        if (!--m->references)
        {
            litryn_deallocate(m->allocator, m, litryn_page_line_boxes_bytes(m->count),
                              _Alignof(litryn_page_line_boxes));
        }
    }
}

size_t litryn_page_line_boxes_count(const litryn_page_line_boxes *c)
{
    return c->count;
}

const litryn_line_box *litryn_page_line_boxes_at(const litryn_page_line_boxes *c)
{
    return c->boxes;
}

litryn_allocator litryn_page_line_boxes_allocator(const litryn_page_line_boxes *c)
{
    return c->allocator;
}

const litryn_page_lines *litryn_page_lines_find(const litryn_page_lines *e, size_t count,
                                                size_t line, size_t *hint, size_t *walked)
{
    size_t p = *hint < count ? *hint : 0;
    size_t read = 0;
    const litryn_page_lines *found = NULL;
    for (size_t step = 0; step < 4 && p < count; ++step, ++p)
    {
        if (line >= e[p].first_line && line - e[p].first_line < e[p].count)
        {
            found = &e[p];
            break;
        }
        ++read;
        if (line < e[p].first_line)
        {
            break;
        }
    }
    if (!found)
    {
        /* The last page starting at or before the line. */
        size_t lo = 0;
        size_t hi = count;
        while (hi - lo > 1)
        {
            const size_t mid = lo + (hi - lo) / 2;
            ++read;
            if (e[mid].first_line <= line)
            {
                lo = mid;
            }
            else
            {
                hi = mid;
            }
        }
        p = lo;
        found = &e[lo];
    }
    *hint = p;
    if (walked)
    {
        *walked += read;
    }
    return found;
}
