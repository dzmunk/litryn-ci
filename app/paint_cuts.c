#include "paint_cuts.h"
#include <stdint.h>

void litryn_paint_cuts_destroy(litryn_paint_cuts *out)
{
    litryn_vector_destroy(&out->cuts);
    litryn_vector_destroy(&out->ends);
    litryn_vector_destroy(&out->line_cuts);
    litryn_vector_destroy(&out->order);
}

bool litryn_paint_cuts_init(litryn_paint_cuts *out, litryn_allocator a, size_t pages, size_t lines)
{
    *out = (litryn_paint_cuts){0};
    litryn_vector *vectors[] = {&out->cuts, &out->ends, &out->line_cuts, &out->order};
    for (size_t i = 0; i < sizeof(vectors) / sizeof(*vectors); ++i)
    {
        if (litryn_vector_init(vectors[i], a, sizeof(size_t), _Alignof(size_t)) != LITRYN_OK)
        {
            return false;
        }
    }
    if (litryn_vector_reserve_exact(&out->ends, pages ? pages : 1) != LITRYN_OK ||
        litryn_vector_reserve_exact(&out->line_cuts, lines ? lines : 1) != LITRYN_OK)
    {
        return false;
    }
    size_t *index = out->line_cuts.data;
    for (size_t i = 0; i < lines; ++i)
    {
        index[i] = SIZE_MAX;
    }
    out->line_cuts.length = lines;
    return true;
}

static bool finish_page(litryn_paint_cuts *out)
{
    const size_t end = out->cuts.length / 2;
    return litryn_vector_push(&out->ends, &end, sizeof(end)) == LITRYN_OK;
}

bool litryn_paint_cuts_take(litryn_paint_cuts *out, const size_t *pairs, size_t count)
{
    return count <= SIZE_MAX / 2 &&
           (!count || litryn_vector_append(&out->cuts, pairs, 2 * count) == LITRYN_OK) &&
           finish_page(out);
}

bool litryn_paint_cuts_page(litryn_paint_cuts *out, size_t first_line, size_t count,
                            const size_t *line_texts, size_t origin, size_t end)
{
    if (!line_texts || !count)
    {
        return finish_page(out);
    }
    if (first_line > out->line_cuts.length || count > out->line_cuts.length - first_line)
    {
        return false;
    }
    while (count && line_texts[2 * first_line] == SIZE_MAX)
    {
        ++first_line;
        --count;
    }
    if (!count)
    {
        return finish_page(out);
    }
    if (count > (SIZE_MAX - out->cuts.length) / 2 ||
        litryn_vector_reserve(&out->order, count) != LITRYN_OK ||
        litryn_vector_reserve(&out->cuts, out->cuts.length + 2 * count) != LITRYN_OK)
    {
        return false;
    }
    size_t *pairs = (size_t *)out->cuts.data + out->cuts.length;
    size_t *order = out->order.data;
    size_t n = 0;
    for (size_t k = first_line; k < first_line + count; ++k)
    {
        const size_t start = line_texts[2 * k];
        const size_t stop = line_texts[2 * k + 1];
        if (start == SIZE_MAX || start < origin || stop <= start || stop > end)
        {
            continue;
        }
        size_t j = n++;
        while (j && pairs[2 * j - 2] > start - origin)
        {
            pairs[2 * j] = pairs[2 * j - 2];
            pairs[2 * j + 1] = pairs[2 * j - 1];
            order[j] = order[j - 1];
            --j;
        }
        pairs[2 * j] = start - origin;
        pairs[2 * j + 1] = stop - origin;
        order[j] = k;
    }
    /* Overlapping lines keep the page whole. Publish no partial index. */
    for (size_t j = 1; j < n; ++j)
    {
        if (pairs[2 * j] < pairs[2 * j - 1])
        {
            return finish_page(out);
        }
    }
    size_t *index = out->line_cuts.data;
    for (size_t j = 0; j < n; ++j)
    {
        index[order[j]] = j;
    }
    out->cuts.length += 2 * n;
    return finish_page(out);
}
