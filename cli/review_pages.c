#include "compile_trial.h"
#include "native_scene.h"
#include "resource_digest.h"
#include <stdlib.h>
#include <string.h>

/* Across two independent compiles a display chunk id is local to one composition. Compare
 * the actual paint without source positions or the editor's frame metadata. The digest only
 * selects pages to look at. It never certifies a check or gives permission to edit. */
typedef struct review_page
{
    unsigned char paint[32];
    size_t number, previous;
} review_page;

static litryn_result painted(void *context, const litryn_text_svg_painted_page *p)
{
    litryn_vector *pages = context;
    review_page page = {.number = pages->length + 1};
    const litryn_result r = litryn_resource_digest(p->paint, p->paint_length, page.paint);
    return r == LITRYN_OK ? litryn_vector_append(pages, &page, 1) : r;
}

litryn_result litryn_trial_paint(litryn_allocator scratch, const litryn_native_scene *scene,
                                 size_t count, litryn_vector *pages)
{
    litryn_vector numbers = {0};
    litryn_result r = litryn_vector_init(pages, litryn_allocator_system(), sizeof(review_page),
                                         _Alignof(review_page));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&numbers, scratch, sizeof(size_t), _Alignof(size_t));
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        r = litryn_vector_append(&numbers, &i, 1);
    }
    if (r == LITRYN_OK)
    {
        litryn_text_svg_paging paging = {.page = painted, .user = pages, .isolated = true};
        litryn_text_svg_work work = {0};
        litryn_text_svg_limits limits = litryn_text_svg_unlimited();
        limits.glyph_runs = true;
        r = litryn_native_scene_svg_pages(scene, scratch, limits, numbers.data, count, &work,
                                          &paging);
    }
    litryn_vector_destroy(&numbers);
    return r;
}

static int by_number(const void *a, const void *b)
{
    const review_page *x = a;
    const review_page *y = b;
    return (x->number > y->number) - (x->number < y->number);
}

static int by_paint(const void *a, const void *b)
{
    const review_page *x = a;
    const review_page *y = b;
    const int order = memcmp(x->paint, y->paint, sizeof(x->paint));
    return order ? order : by_number(a, b);
}

/* Pair like pages once each, including repeated pages. A page may simply have moved. The
 * compiler has still checked it. When a page disappeared, look at its surviving successor. */
litryn_result litryn_trial_pages(litryn_page_selection *out, litryn_vector *before,
                                 litryn_vector *after)
{
    review_page *old = before->data;
    review_page *now = after->data;
    /* Prefer exact positional matches. When a change makes a page look like its neighbour,
     * the unchanged neighbour must not take its place in the review list. */
    if (before->length == after->length)
    {
        for (size_t i = 0; i < after->length; ++i)
        {
            if (!memcmp(old[i].paint, now[i].paint, sizeof(now[i].paint)))
            {
                now[i].previous = old[i].previous = i + 1;
            }
        }
    }
    if (before->length > 1)
    {
        qsort(old, before->length, sizeof(*old), by_paint);
    }
    if (after->length > 1)
    {
        qsort(now, after->length, sizeof(*now), by_paint);
    }
    size_t at = 0;
    for (size_t i = 0; i < after->length; ++i)
    {
        if (now[i].previous)
        {
            continue;
        }
        while (at < before->length &&
               (old[at].previous || memcmp(old[at].paint, now[i].paint, sizeof(now[i].paint)) < 0))
        {
            ++at;
        }
        if (at < before->length && !memcmp(old[at].paint, now[i].paint, sizeof(now[i].paint)))
        {
            now[i].previous = old[at++].number;
        }
    }
    if (before->length > 1)
    {
        qsort(old, before->length, sizeof(*old), by_number);
    }
    for (size_t i = 0; i < before->length; ++i)
    {
        old[i].previous = 0;
    }
    if (after->length > 1)
    {
        qsort(now, after->length, sizeof(*now), by_number);
    }
    *out = (litryn_page_selection){0};
    litryn_result r =
        litryn_vector_init(&out->ranges, after->allocator, sizeof(litryn_changed_range),
                           _Alignof(litryn_changed_range));
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&out->by_number, after->allocator, sizeof(litryn_proof_page),
                               _Alignof(litryn_proof_page));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_reserve_exact(&out->by_number, after->length);
    }
    size_t first = 0;
    size_t previous = 0;
    for (size_t i = 0; r == LITRYN_OK && i < after->length; ++i)
    {
        const bool changed = !now[i].previous;
        const bool next = i && !now[i - 1].previous;
        const bool gap = before->length > after->length && now[i].previous > previous + 1;
        const litryn_proof_page page = {.changed = changed};
        r = litryn_vector_append(&out->by_number, &page, 1);
        if (r != LITRYN_OK)
        {
            break;
        }
        if (changed)
        {
            ++out->changed;
            if (!next)
            {
                first = i + 1;
            }
            if (i + 1 == after->length || now[i + 1].previous)
            {
                const litryn_changed_range range = {.first = first, .last = i + 1};
                r = litryn_vector_append(&out->ranges, &range, 1);
            }
        }
        if (out->count < LITRYN_REVIEW_PAGES && (changed || next || gap))
        {
            out->numbers[out->count++] = i + 1;
        }
        previous = now[i].previous;
    }
    return r;
}
