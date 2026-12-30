#ifndef LITRYN_TEST_NATIVE_HIGHLIGHT_H
#define LITRYN_TEST_NATIVE_HIGHLIGHT_H

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native_edit.h"
#include "turn_map.h"

/* Patches of a highlight (litryn_native_edit_highlight), in memory of the system's. */
static inline litryn_vector test_patches(void)
{
    litryn_vector patches;
    if (litryn_vector_init(&patches, litryn_allocator_system(), sizeof(litryn_native_edit_patch),
                           _Alignof(litryn_native_edit_patch)) != LITRYN_OK)
    {
        abort();
    }
    return patches;
}

static inline bool test_patches_equal(const litryn_vector *a, const litryn_vector *b)
{
    const litryn_native_edit_patch *const x = a->data;
    const litryn_native_edit_patch *const y = b->data;
    bool same = a->length == b->length;
    for (size_t i = 0; same && i < a->length; ++i)
    {
        same = x[i].frame == y[i].frame && x[i].bent == y[i].bent &&
               !memcmp(x[i].corners, y[i].corners, sizeof(x[i].corners));
    }
    return same;
}

static inline int test_patch_order(const void *x, const void *y)
{
    const litryn_native_edit_patch *const a = x;
    const litryn_native_edit_patch *const b = y;
    const litryn_i64 p[4] = {(litryn_i64)a->frame, a->corners[1], a->corners[5], a->corners[0]};
    const litryn_i64 q[4] = {(litryn_i64)b->frame, b->corners[1], b->corners[5], b->corners[0]};
    for (size_t k = 0; k < 4; ++k)
    {
        if (p[k] != q[k])
        {
            return p[k] < q[k] ? -1 : 1;
        }
    }
    return 0;
}

/* What cells[0, count) cover on `page`, by the cells alone: those of a frame with one top and one
 * bottom are put together while any two touch or overlap, and a turned one stands by itself, after
 * the others and in the order given. */
static inline litryn_vector test_cells_cover(const litryn_native_edit *v, size_t page,
                                             const size_t *cells, size_t count)
{
    litryn_native_edit_view shape;
    litryn_vector patches = test_patches();
    litryn_vector turned = test_patches();
    bool read = litryn_native_edit_get(v, &shape) == LITRYN_OK;
    for (size_t i = 0; read && i < count; ++i)
    {
        litryn_native_edit_cell c;
        litryn_line_box box = {.frame = SIZE_MAX};
        size_t hint = page;
        read = litryn_native_edit_read_cell(v, cells[i], &c) == LITRYN_OK &&
               (!shape.framed || litryn_native_edit_line_box(v, c.line, &hint, &box) == LITRYN_OK);
        if (!read || c.page != page)
        {
            continue;
        }
        litryn_native_edit_patch p = {
            {c.left, c.top, c.right, c.top, c.right, c.bottom, c.left, c.bottom},
            box.frame,
            c.bent};
        litryn_native_edit_patch *const all = patches.data;
        for (size_t k = 0; !c.bent && k < patches.length;)
        {
            const litryn_i64 *const q = all[k].corners;
            if (all[k].frame != p.frame || q[1] != p.corners[1] || q[5] != p.corners[5] ||
                q[0] > p.corners[2] || q[2] < p.corners[0])
            {
                ++k;
                continue;
            }
            p.corners[0] = p.corners[6] = q[0] < p.corners[0] ? q[0] : p.corners[0];
            p.corners[2] = p.corners[4] = q[2] > p.corners[2] ? q[2] : p.corners[2];
            all[k] = all[--patches.length];
            k = 0;
        }
        for (size_t k = 0; c.bent && read && k < 8; k += 2)
        {
            litryn_native_edit_bend e;
            int64_t at[2] = {0, 0};
            read = litryn_native_edit_bend_get(v, cells[i], &e) == LITRYN_OK &&
                   litryn_turn_point(e.axes, e.place, e.anchor, p.corners[k], p.corners[k + 1],
                                     at) == LITRYN_OK;
            p.corners[k] = at[0];
            p.corners[k + 1] = at[1];
        }
        read = read && litryn_vector_push(c.bent ? &turned : &patches, &p, sizeof(p)) == LITRYN_OK;
    }
    if (!read)
    {
        abort();
    }
    if (patches.length)
    {
        qsort(patches.data, patches.length, sizeof(litryn_native_edit_patch), test_patch_order);
    }
    for (size_t i = 0; i < turned.length; ++i)
    {
        if (litryn_vector_push(&patches, (litryn_native_edit_patch *)turned.data + i,
                               sizeof(litryn_native_edit_patch)) != LITRYN_OK)
        {
            abort();
        }
    }
    litryn_vector_destroy(&turned);
    return patches;
}

/* Whether a range stands and its highlight, page by page, is what cells[0, count) cover. */
static inline bool test_highlight_is(const litryn_native_edit *v, litryn_inspection_identity id,
                                     size_t anchor, size_t focus, const size_t *cells, size_t count)
{
    litryn_native_edit_view shape;
    size_t work;
    bool same = litryn_native_edit_get(v, &shape) == LITRYN_OK &&
                litryn_native_edit_range_stands(v, id, anchor, focus, &work) == LITRYN_OK;
    litryn_vector patches = test_patches();
    for (size_t page = 0; same && page < shape.pages; ++page)
    {
        litryn_vector expected = test_cells_cover(v, page, cells, count);
        same = litryn_native_edit_highlight(v, id, anchor, focus, page, &patches, &work) ==
                   LITRYN_OK &&
               test_patches_equal(&patches, &expected);
        litryn_vector_destroy(&expected);
    }
    litryn_vector_destroy(&patches);
    return same;
}

/* Whether two indexes of the same cells answer a range alike: one refusal, or one highlight on
 * every page. */
static inline bool test_highlights_equal(const litryn_native_edit *a, const litryn_native_edit *b,
                                         litryn_inspection_identity id, size_t anchor, size_t focus)
{
    litryn_native_edit_view shape;
    size_t work;
    const litryn_result stands = litryn_native_edit_range_stands(a, id, anchor, focus, &work);
    bool same = litryn_native_edit_get(a, &shape) == LITRYN_OK &&
                stands == litryn_native_edit_range_stands(b, id, anchor, focus, &work);
    litryn_vector x = test_patches();
    litryn_vector y = test_patches();
    for (size_t page = 0; same && stands == LITRYN_OK && page < shape.pages; ++page)
    {
        same = litryn_native_edit_highlight(a, id, anchor, focus, page, &x, &work) == LITRYN_OK &&
               litryn_native_edit_highlight(b, id, anchor, focus, page, &y, &work) == LITRYN_OK &&
               test_patches_equal(&x, &y);
    }
    litryn_vector_destroy(&x);
    litryn_vector_destroy(&y);
    return same;
}

/* A range's highlight as numbers for the page's reader to answer again (highlightAnswer in
 * inspection_reader.mjs): of every page how many patches and the visits, then each patch's frame
 * (-1: none), whether it is bent and its corners. */
static inline bool test_highlight_write(FILE *file, const litryn_native_edit *v,
                                        litryn_inspection_identity id, size_t anchor, size_t focus)
{
    litryn_native_edit_view shape;
    litryn_vector patches = test_patches();
    bool written = litryn_native_edit_get(v, &shape) == LITRYN_OK;
    for (size_t page = 0; written && page < shape.pages; ++page)
    {
        size_t work = 0;
        written = litryn_native_edit_highlight(v, id, anchor, focus, page, &patches, &work) ==
                      LITRYN_OK &&
                  fprintf(file, " %zu %zu", patches.length, work) > 0;
        const litryn_native_edit_patch *const p = patches.data;
        for (size_t i = 0; written && i < patches.length; ++i)
        {
            const int64_t frame = p[i].frame == SIZE_MAX ? -1 : (int64_t)p[i].frame;
            written = fprintf(file, " %" PRId64 " %d", frame, p[i].bent) > 0;
            for (size_t k = 0; written && k < 8; ++k)
            {
                written = fprintf(file, " %" PRId64, p[i].corners[k]) > 0;
            }
        }
    }
    litryn_vector_destroy(&patches);
    return written;
}

#endif
