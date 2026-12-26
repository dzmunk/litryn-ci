#include "text_decorations.h"

#include <string.h>

/* Whether a scan for decoration bits `decorations` (or, with `color`, for any color or overprint)
 * can pass the chunk at `c` over: none of its suppliers' contexts has any, so each of its mappings
 * with bytes closes an open interval and none opens one (*closes: it has such a mapping). False, to
 * scan it, when a supplier's context is missing: the scan decides whether that refuses. */
static bool passed_over(const litryn_text_itemization_view *v, const litryn_text_place *c,
                        litryn_u32 decorations, bool color, bool *closes)
{
    const litryn_text_chunk *k = c->chunk;
    for (size_t j = 0; j < k->supplier_count; ++j)
    {
        const litryn_typography_context *context =
            litryn_text_context_at(v, litryn_text_place_context(c, j));
        if (!context || (context->values->decoration & decorations) ||
            (color && (context->values->color || context->values->overprint)))
        {
            return false;
        }
    }
    *closes = false;
    for (size_t j = 0; j < k->mapping_count && !*closes; ++j)
    {
        *closes = litryn_text_chunk_mapping(k, j).logical_length != 0;
    }
    return true;
}

litryn_result
litryn_text_strike_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                             const litryn_u32 decorations[LITRYN_TEXT_STRIKE_KINDS],
                             litryn_text_display_strike *out[LITRYN_TEXT_STRIKE_KINDS],
                             size_t out_count[LITRYN_TEXT_STRIKE_KINDS])
{
    /* Every kind in one scan of the mappings, which looks each context up once. */
    litryn_text_display_strike *spans[LITRYN_TEXT_STRIKE_KINDS] = {0};
    size_t count[LITRYN_TEXT_STRIKE_KINDS] = {0};
    for (int pass = 0; pass < 2; ++pass)
    {
        size_t end[LITRYN_TEXT_STRIKE_KINDS] = {0};
        for (size_t k = 0; k < LITRYN_TEXT_STRIKE_KINDS; ++k)
        {
            count[k] = 0;
        }
        litryn_text_cursor chunk_at = {0};
        litryn_text_cursor item_at = {0};
        litryn_text_cursor mapping_at = {0};
        const litryn_u32 wanted = decorations[0] | decorations[1] | decorations[2];
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const litryn_text_place *place = litryn_text_place_at(&chunk_at, v->chunks, c);
            const size_t chunk_end = place->item + place->chunk->item_count;
            bool closes = false;
            if (passed_over(v, place, wanted, false, &closes))
            {
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                if (t->first_mapping > v->mapping_count ||
                    t->mapping_count > v->mapping_count - t->first_mapping)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_text_context_at(v, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    for (size_t k = 0; k < LITRYN_TEXT_STRIKE_KINDS; ++k)
                    {
                        if (!(context->values->decoration & decorations[k]) ||
                            m->logical_start > SIZE_MAX - m->logical_length)
                        {
                            continue;
                        }
                        /* One interval as long as marked text goes on: a space written on both
                         * sides of a comment line is mapped twice. */
                        const size_t stop = m->logical_start + m->logical_length;
                        if (!count[k] || m->logical_start > end[k])
                        {
                            if (spans[k])
                            {
                                spans[k][count[k]] = (litryn_text_display_strike){
                                    m->logical_start, m->logical_length};
                            }
                            ++count[k];
                            end[k] = stop;
                        }
                        else if (stop > end[k])
                        {
                            if (spans[k])
                            {
                                spans[k][count[k] - 1].logical_length += stop - end[k];
                            }
                            end[k] = stop;
                        }
                    }
                }
            }
        }
        if (!count[0] && !count[1] && !count[2])
        {
            break;
        }
        if (pass == 0)
        {
            for (size_t k = 0; k < LITRYN_TEXT_STRIKE_KINDS; ++k)
            {
                if (!count[k])
                {
                    continue;
                }
                const litryn_result s =
                    litryn_allocate(a, count[k] * sizeof(*spans[k]),
                                    _Alignof(litryn_text_display_strike), (void **)&spans[k]);
                if (s != LITRYN_OK)
                {
                    for (size_t x = 0; x < k; ++x)
                    {
                        if (spans[x])
                        {
                            litryn_deallocate(a, spans[x], count[x] * sizeof(*spans[x]),
                                              _Alignof(litryn_text_display_strike));
                        }
                    }
                    return s;
                }
            }
        }
    }
    for (size_t k = 0; k < LITRYN_TEXT_STRIKE_KINDS; ++k)
    {
        out[k] = spans[k];
        out_count[k] = count[k];
    }
    return LITRYN_OK;
}

/* The colour intervals as they are built: the last one's colour and end. */
typedef struct color_spans
{
    litryn_text_display_color *spans;
    size_t count, end;
    litryn_u32 open;
    litryn_ink open_ink;
    litryn_u32 open_gradient;
} color_spans;

static void color_piece(color_spans *s, size_t start, size_t length, litryn_u32 color,
                        litryn_ink ink, litryn_u32 gradient);

/* A piece in the colour text in `values` paints, its overprint folded in, and its gradient. */
static void printed_piece(color_spans *s, size_t start, size_t length,
                          const litryn_typography_values *values)
{
    litryn_u32 color;
    litryn_ink ink;
    litryn_typography_printed(values, &color, &ink);
    color_piece(s, start, length, color, ink, values->gradient);
}

static void color_piece(color_spans *s, size_t start, size_t length, litryn_u32 color,
                        litryn_ink ink, litryn_u32 gradient)
{
    if (!color || start < s->end)
    {
        s->open = 0;
        return;
    }
    if (s->open == color && litryn_ink_equal(&s->open_ink, &ink) && s->open_gradient == gradient &&
        start == s->end)
    {
        if (s->spans)
        {
            s->spans[s->count - 1].logical_length += length;
        }
    }
    else
    {
        if (s->spans)
        {
            s->spans[s->count] =
                (litryn_text_display_color){start, length, color, ink, .gradient = gradient};
        }
        ++s->count;
    }
    s->open = color;
    s->open_ink = ink;
    s->open_gradient = gradient;
    s->end = start + length;
}

litryn_result litryn_text_color_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                          const litryn_text_cap_color *caps, size_t cap_count,
                                          litryn_text_display_color **out, size_t *out_count)
{
    color_spans s = {0};
    for (int pass = 0; pass < 2; ++pass)
    {
        s = (color_spans){.spans = s.spans};
        litryn_text_cursor chunk_at = {0};
        litryn_text_cursor item_at = {0};
        litryn_text_cursor mapping_at = {0};
        size_t cap = 0;
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const litryn_text_place *place = litryn_text_place_at(&chunk_at, v->chunks, c);
            const size_t chunk_end = place->item + place->chunk->item_count;
            bool closes = false;
            while (cap < cap_count && caps[cap].end <= place->logical)
            {
                ++cap;
            }
            const bool capped =
                cap < cap_count && caps[cap].start < place->logical + place->chunk->byte_count;
            if (!capped && passed_over(v, place, 0, true, &closes))
            {
                s.open = closes ? 0 : s.open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_text_context_at(v, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    const size_t lines = litryn_typography_twin(v->contexts, context, m->context);
                    size_t at = m->logical_start;
                    const size_t end = m->logical_start + m->logical_length;
                    while (cap < cap_count && caps[cap].end <= at)
                    {
                        ++cap;
                    }
                    /* Before a cap, the cap, then after it: each piece its own colour. */
                    while (cap < cap_count && caps[cap].start < end)
                    {
                        if (at < caps[cap].start)
                        {
                            printed_piece(&s, at, caps[cap].start - at, context->values);
                            at = caps[cap].start;
                        }
                        const size_t stop = caps[cap].end < end ? caps[cap].end : end;
                        const litryn_typography_context *twin =
                            caps[cap].twin && lines ? litryn_text_context_at(v, lines - 1)
                                                    : context;
                        if (!twin)
                        {
                            return LITRYN_ERROR_INVALID_ARGUMENT;
                        }
                        if (caps[cap].twin)
                        {
                            printed_piece(&s, at, stop - at, twin->values);
                        }
                        else
                        {
                            color_piece(&s, at, stop - at, caps[cap].color, caps[cap].ink,
                                        caps[cap].gradient);
                        }
                        at = stop;
                        if (caps[cap].end > end)
                        {
                            break;
                        }
                        ++cap;
                    }
                    if (at < end)
                    {
                        printed_piece(&s, at, end - at, context->values);
                    }
                }
            }
        }
        if (!s.count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result r =
                litryn_allocate(a, s.count * sizeof(*s.spans), _Alignof(litryn_text_display_color),
                                (void **)&s.spans);
            if (r != LITRYN_OK)
            {
                return r;
            }
        }
    }
    *out = s.spans;
    *out_count = s.count;
    return LITRYN_OK;
}

litryn_result litryn_text_cap_colors(litryn_allocator a, const litryn_text_itemization_view *v,
                                     const litryn_typesetting_result *shaped,
                                     litryn_text_cap_color **out, size_t *count)
{
    litryn_typesetting_view text;
    litryn_result s = litryn_typesetting_get(shaped, &text);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *out = NULL;
    *count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        size_t n = 0;
        for (size_t p = text.first_styled; p < text.paragraph_count;
             p = litryn_typesetting_next_styled(&text, p))
        {
            const litryn_typesetting_paragraph tp_shaped =
                litryn_typesetting_paragraph_at(&text, p);
            const litryn_typesetting_paragraph *tp = &tp_shaped;
            if (!tp->has_cap && tp->first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE)
            {
                continue;
            }
            const litryn_text_paragraph own = litryn_text_paragraph_get(v, tp->input_paragraph);
            const litryn_publishing_paragraph *block = own.record->paragraph_defaults;
            size_t start = SIZE_MAX;
            size_t end = 0;
            for (size_t r = tp->first_run;
                 block->cap_from_scope && r < tp->first_run + tp->run_count; ++r)
            {
                if (litryn_typesetting_run_at(&text, r).record->drop_cap)
                {
                    start = start < litryn_typesetting_run_at(&text, r).logical_start
                                ? start
                                : litryn_typesetting_run_at(&text, r).logical_start;
                    end = litryn_typesetting_run_at(&text, r).logical_start +
                          litryn_typesetting_run_at(&text, r).record->logical_length;
                }
            }
            const size_t line_start = tp->logical_start;
            const size_t line_end = tp->first_line == LITRYN_TYPESETTING_FIRST_LINE_NONE
                                        ? line_start
                                        : line_start + tp->first_line;
            if (start >= end)
            {
                start = end = line_end;
            }
            if (line_start < start && line_start < line_end)
            {
                if (*out)
                {
                    (*out)[n] = (litryn_text_cap_color){.start = line_start,
                                                        .end = start < line_end ? start : line_end,
                                                        .twin = true};
                }
                ++n;
            }
            if (start < end)
            {
                const litryn_typography_context *style =
                    litryn_typography_cap_context(v->typography, block, own.context);
                if (!style)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (*out)
                {
                    (*out)[n] = (litryn_text_cap_color){
                        .start = start, .end = end, .gradient = style->values->gradient};
                    litryn_typography_printed(style->values, &(*out)[n].color, &(*out)[n].ink);
                }
                ++n;
            }
            if (end < line_end)
            {
                if (*out)
                {
                    (*out)[n] =
                        (litryn_text_cap_color){.start = end > line_start ? end : line_start,
                                                .end = line_end,
                                                .twin = true};
                }
                ++n;
            }
        }
        if (!n || *out)
        {
            *count = n;
            break;
        }
        s = litryn_allocate(a, n * sizeof(litryn_text_cap_color), _Alignof(litryn_text_cap_color),
                            (void **)out);
        if (s != LITRYN_OK)
        {
            return s;
        }
    }
    return LITRYN_OK;
}

static bool same_quantity(litryn_quantity_length a, litryn_quantity_length b)
{
    return a.absolute.numerator == b.absolute.numerator &&
           a.absolute.denominator == b.absolute.denominator &&
           a.absolute.negative == b.absolute.negative && a.em.numerator == b.em.numerator &&
           a.em.denominator == b.em.denominator && a.em.negative == b.em.negative;
}

static bool same_line(const litryn_text_display_line *a, const litryn_typography_line *b)
{
    return a->color == b->color && litryn_ink_equal(&a->ink, &b->ink) && a->set == b->set &&
           same_quantity(a->width, b->width) && same_quantity(a->offset, b->offset) &&
           a->dash_count == b->dash_count && a->dash == b->dash && a->gradient == b->gradient;
}

litryn_result litryn_text_line_intervals(litryn_allocator a, const litryn_text_itemization_view *v,
                                         litryn_u32 bit, litryn_text_display_line **out,
                                         size_t *out_count)
{
    litryn_text_display_line *spans = NULL;
    size_t count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        size_t end = 0;
        bool open = false;
        litryn_text_display_line last = {0};
        litryn_text_cursor chunk_at = {0};
        litryn_text_cursor item_at = {0};
        litryn_text_cursor mapping_at = {0};
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const litryn_text_place *place = litryn_text_place_at(&chunk_at, v->chunks, c);
            const size_t chunk_end = place->item + place->chunk->item_count;
            bool closes = false;
            if (passed_over(v, place, bit, false, &closes))
            {
                open = closes ? false : open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_text_context_at(v, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    const litryn_typography_line *line =
                        bit == LITRYN_TYPOGRAPHY_UNDERLINE  ? &context->values->underline
                        : bit == LITRYN_TYPOGRAPHY_OVERLINE ? &context->values->overline
                                                            : &context->values->strike;
                    if (!(context->values->decoration & bit) || (!line->color && !line->set) ||
                        m->logical_start < end)
                    {
                        open = false;
                        continue;
                    }
                    if (open && same_line(&last, line) && m->logical_start == end)
                    {
                        if (spans)
                        {
                            spans[count - 1].logical_length += m->logical_length;
                        }
                    }
                    else
                    {
                        last = (litryn_text_display_line){.logical_start = m->logical_start,
                                                          .logical_length = m->logical_length,
                                                          .color = line->color,
                                                          .ink = line->ink,
                                                          .set = line->set,
                                                          .width = line->width,
                                                          .offset = line->offset,
                                                          .dash_count = line->dash_count,
                                                          .dash = line->dash,
                                                          .gradient = line->gradient};
                        if (spans)
                        {
                            spans[count] = last;
                        }
                        ++count;
                    }
                    open = true;
                    end = m->logical_start + m->logical_length;
                }
            }
        }
        if (!count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result s = litryn_allocate(
                a, count * sizeof(*spans), _Alignof(litryn_text_display_line), (void **)&spans);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    *out = spans;
    *out_count = count;
    return LITRYN_OK;
}

/* Whether a scan for text-strokes can pass the chunk at `c` over, as passed_over does for
 * decorations. */
static bool stroke_passed_over(const litryn_text_itemization_view *v, const litryn_text_place *c,
                               bool *closes)
{
    const litryn_text_chunk *k = c->chunk;
    for (size_t j = 0; j < k->supplier_count; ++j)
    {
        const litryn_typography_context *context =
            litryn_text_context_at(v, litryn_text_place_context(c, j));
        if (!context || context->values->stroked)
        {
            return false;
        }
    }
    *closes = false;
    for (size_t j = 0; j < k->mapping_count && !*closes; ++j)
    {
        *closes = litryn_text_chunk_mapping(k, j).logical_length != 0;
    }
    return true;
}

litryn_result litryn_text_stroke_intervals(litryn_allocator a,
                                           const litryn_text_itemization_view *v,
                                           litryn_text_display_line **out, size_t *out_count)
{
    litryn_text_display_line *spans = NULL;
    size_t count = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        count = 0;
        size_t end = 0;
        bool open = false;
        litryn_text_display_line last = {0};
        litryn_text_cursor chunk_at = {0};
        litryn_text_cursor item_at = {0};
        litryn_text_cursor mapping_at = {0};
        for (size_t c = 0, i = 0; c < v->chunk_count; ++c)
        {
            const litryn_text_place *place = litryn_text_place_at(&chunk_at, v->chunks, c);
            const size_t chunk_end = place->item + place->chunk->item_count;
            bool closes = false;
            if (stroke_passed_over(v, place, &closes))
            {
                open = closes ? false : open;
                i = chunk_end;
                continue;
            }
            for (; i < chunk_end; ++i)
            {
                const litryn_text_item t_value = litryn_text_item_at(v, &item_at, i);
                const litryn_text_item *t = &t_value;
                for (size_t j = t->first_mapping; j < t->first_mapping + t->mapping_count; ++j)
                {
                    const litryn_text_mapping m_value = litryn_text_mapping_at(v, &mapping_at, j);
                    const litryn_text_mapping *m = &m_value;
                    if (!m->logical_length)
                    {
                        continue;
                    }
                    const litryn_typography_context *context =
                        litryn_text_context_at(v, m->context);
                    if (!context)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    litryn_typography_line line = context->values->text_stroke;
                    if (!litryn_typography_stroke_printed(context->values, &line.color,
                                                          &line.ink) ||
                        m->logical_start < end)
                    {
                        open = false;
                        continue;
                    }
                    line.set &= LITRYN_TYPOGRAPHY_LINE_WIDTH | LITRYN_TYPOGRAPHY_LINE_JOIN;
                    line.dash_count = 0;
                    if (open && same_line(&last, &line) && last.join == line.join &&
                        m->logical_start == end)
                    {
                        if (spans)
                        {
                            spans[count - 1].logical_length += m->logical_length;
                        }
                    }
                    else
                    {
                        last = (litryn_text_display_line){.logical_start = m->logical_start,
                                                          .logical_length = m->logical_length,
                                                          .color = line.color,
                                                          .ink = line.ink,
                                                          .set = line.set,
                                                          .width = line.width,
                                                          .join = line.join};
                        if (spans)
                        {
                            spans[count] = last;
                        }
                        ++count;
                    }
                    open = true;
                    end = m->logical_start + m->logical_length;
                }
            }
        }
        if (!count)
        {
            break;
        }
        if (pass == 0)
        {
            const litryn_result s = litryn_allocate(
                a, count * sizeof(*spans), _Alignof(litryn_text_display_line), (void **)&spans);
            if (s != LITRYN_OK)
            {
                return s;
            }
        }
    }
    *out = spans;
    *out_count = count;
    return LITRYN_OK;
}
