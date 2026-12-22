/* Where pages stand relative to one another in a spread. */
#include "layout_unit.h"
#include "native_scene_internal.h"

/* A length that may be zero or negative, such as a place in a spread, in layout units. */
static litryn_result signed_units(litryn_quantity_length length, litryn_layout_unit *out)
{
    *out = 0;
    if (!length.absolute.numerator)
    {
        return length.em.numerator ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    const bool negative = length.absolute.negative;
    length.absolute.negative = false;
    TRY(litryn_layout_from_length(length, out));
    *out = negative ? -*out : *out;
    return LITRYN_OK;
}

/* Where each page of a spread stands when the editor's preview shows its pages side by side
 * (litryn_text_svg_spread_page), from its place in the spread and its paper; a page alone has kind
 * zero. A spread's pages are consecutive in page order, its first marked by the spread's call. */
litryn_result litryn_native_scene_spread_places(litryn_native_scene *s,
                                                const litryn_publishing_view *model)
{
    TRY(litryn_vector_reserve(&s->spreads, model->page_count));
    for (size_t p = 0; p < model->page_count;)
    {
        size_t end = p + 1;
        const litryn_publishing_page *first = litryn_publishing_page_definition_at(model->order, p);
        if (first->in_spread && first->spread.length)
        {
            while (end < model->page_count)
            {
                const litryn_publishing_page *next =
                    litryn_publishing_page_definition_at(model->order, end);
                if (!next->in_spread || next->spread.length)
                {
                    break;
                }
                ++end;
            }
        }
        if (end == p + 1)
        {
            const litryn_text_svg_spread_page alone = {0};
            TRY(litryn_vector_append(&s->spreads, &alone, 1));
            ++p;
            continue;
        }
        /* The box around its pages, then each page's place in it. */
        litryn_layout_unit low[2] = {INT64_MAX, INT64_MAX};
        litryn_layout_unit high[2] = {INT64_MIN, INT64_MIN};
        for (int pass = 0; pass < 2; ++pass)
        {
            litryn_layout_unit bottom = 0;
            for (size_t k = p; k < end; ++k)
            {
                TRY(charge(s, 1));
                const litryn_publishing_page *page =
                    litryn_publishing_page_definition_at(model->order, k);
                litryn_layout_unit at[2];
                litryn_layout_unit size[2];
                TRY(signed_units(page->spread_at[0], &at[0]));
                TRY(signed_units(page->spread_at[1], &at[1]));
                TRY(litryn_layout_from_length(page->paper->width, &size[0]));
                TRY(litryn_layout_from_length(page->paper->height, &size[1]));
                if (!pass)
                {
                    for (size_t axis = 0; axis < 2; ++axis)
                    {
                        low[axis] = at[axis] < low[axis] ? at[axis] : low[axis];
                        high[axis] =
                            at[axis] + size[axis] > high[axis] ? at[axis] + size[axis] : high[axis];
                    }
                    continue;
                }
                const litryn_text_svg_spread_page place = {
                    .kind = k == p         ? 1
                            : k + 1 == end ? 3
                                           : 2,
                    .left = at[0] - low[0],
                    .half = (high[0] - low[0]) / 2,
                    .rise = k == p ? at[1] - low[1] : at[1] - bottom,
                    .tail = k + 1 == end ? high[1] - (at[1] + size[1]) : 0};
                bottom = at[1] + size[1];
                TRY(litryn_vector_append(&s->spreads, &place, 1));
            }
        }
        p = end;
    }
    return LITRYN_OK;
}
