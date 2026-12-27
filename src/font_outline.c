#include "font_outline.h"
#include "font_opentype_internal.h"
#include "hash_slot.h"
#include "integer_ratio.h"
#include <hb.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

typedef struct entry
{
    litryn_u64 face;
    litryn_u32 glyph;
    litryn_i64 left, top, right, bottom;
    bool empty;
} entry;

typedef struct bounds_sink
{
    double left, top, right, bottom;
    bool seen;
    size_t segments, limit;
    int64_t budget;
    litryn_result status;
} bounds_sink;

/* t * u / 2^32, rounded down. */
static litryn_result turn_part(int64_t t, int64_t u, int64_t *out)
{
    litryn_u64 q = 0, rest = 0;
    const litryn_u64 mt = t < 0 ? 0 - (litryn_u64)t : (litryn_u64)t;
    const litryn_u64 mu = u < 0 ? 0 - (litryn_u64)u : (litryn_u64)u;
    if (mt && mu)
    {
        const litryn_result r = litryn_integer_product_ratio(mt, mu, UINT64_C(1) << 32, &q, &rest);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    if (q >= (litryn_u64)INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool negative = (t < 0) != (u < 0);
    *out = negative ? -(int64_t)q - (rest != 0) : (int64_t)q;
    return LITRYN_OK;
}

/* A turned glyph: its upright hull's corners through its axes about its
 * origin, (a u + c v, b u + d v) (a rotation's (tx u - ty v, ty u + tx v)), each product floored,
 * c v as -((-c) v), bounded outward by a unit. */
static litryn_result turned_hull(const litryn_layout_unit axes[4], litryn_layout_unit x,
                                 litryn_layout_unit y, litryn_inspection_outline *o)
{
    const int64_t us[2] = {o->left - x, o->right - x}, vs[2] = {o->top - y, o->bottom - y};
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = 0; k < 4; ++k)
    {
        const int64_t u = us[k & 1], v = vs[k >> 1];
        int64_t a, b, c, d;
        litryn_result r = turn_part(axes[0], u, &a);
        r = r == LITRYN_OK ? turn_part(-axes[2], v, &b) : r;
        r = r == LITRYN_OK ? turn_part(axes[1], u, &c) : r;
        r = r == LITRYN_OK ? turn_part(axes[3], v, &d) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        const int64_t px = a - b, py = c + d;
        box[0] = px < box[0] ? px : box[0];
        box[1] = py < box[1] ? py : box[1];
        box[2] = px > box[2] ? px : box[2];
        box[3] = py > box[3] ? py : box[3];
    }
    o->left = x + box[0] - 1;
    o->top = y + box[1] - 1;
    o->right = x + box[2] + 2;
    o->bottom = y + box[3] + 2;
    return LITRYN_OK;
}

static void point(bounds_sink *s, float x, float y)
{
    if (s->status != LITRYN_OK)
    {
        return;
    }
    if (!isfinite(x) || !isfinite(y) || x < -1000000 || x > 1000000 || y < -1000000 || y > 1000000)
    {
        s->status = LITRYN_ERROR_LIMIT;
        s->budget = 0;
        return;
    }
    if (!s->seen)
    {
        s->left = s->right = x;
        s->top = s->bottom = -(double)y;
        s->seen = true;
    }
    else
    {
        if (x < s->left)
        {
            s->left = x;
        }
        if (x > s->right)
        {
            s->right = x;
        }
        if (-(double)y < s->top)
        {
            s->top = -(double)y;
        }
        if (-(double)y > s->bottom)
        {
            s->bottom = -(double)y;
        }
    }
}

static void segment(bounds_sink *s)
{
    if (s->status != LITRYN_OK)
    {
        return;
    }
    if (s->segments == s->limit)
    {
        s->status = LITRYN_ERROR_LIMIT;
        s->budget = 0;
    }
    else
    {
        ++s->segments;
    }
}

static void move_to(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d);
    point(d, x, y);
}

static void quadratic_to(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                         float b, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d);
    point(d, x, y);
    point(d, a, b);
}

static void cubic_to(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                     float b, float c, float e, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d);
    point(d, x, y);
    point(d, a, b);
    point(d, c, e);
}

static void close_path(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d);
}

static int64_t *remaining(hb_draw_funcs_t *f, void *d, void *u)
{
    (void)f;
    (void)u;
    return &((bounds_sink *)d)->budget;
}

static litryn_i64 outward(double n, bool ceiling)
{
    litryn_i64 i = (litryn_i64)n;
    if (ceiling && (double)i < n)
    {
        ++i;
    }
    if (!ceiling && (double)i > n)
    {
        --i;
    }
    return i;
}

litryn_result litryn_font_outline_coordinate(litryn_i64 design, litryn_i64 size,
                                             litryn_u64 numerator, litryn_u64 denominator,
                                             litryn_u32 upem, bool ceiling, litryn_i64 origin,
                                             litryn_i64 *out)
{
    litryn_u64 a = design < 0 ? (litryn_u64)(-(design + 1)) + 1 : (litryn_u64)design;
    if (!out || size < 0 || !upem || !numerator || !denominator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (a && (litryn_u64)size > UINT64_MAX / a)
    {
        return LITRYN_ERROR_LIMIT;
    }
    a *= (litryn_u64)size;
    if (denominator > UINT64_MAX / upem)
    {
        return LITRYN_ERROR_LIMIT;
    }
    denominator *= upem;
    litryn_u64 q;
    litryn_u64 remainder;
    TRY(litryn_integer_product_ratio(a, numerator, denominator, &q, &remainder));
    if (q > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (remainder && ceiling == (design >= 0))
    {
        ++q;
    }
    if (q > INT64_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_i64 n = design < 0 ? -(litryn_i64)q : (litryn_i64)q;
    if ((n > 0 && origin > INT64_MAX - n) || (n < 0 && origin < INT64_MIN - n))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = origin + n;
    return LITRYN_OK;
}

static litryn_result emit(const litryn_text_display_view *d, const bool *skip,
                          const bool *skip_draws, hb_font_t **fonts, entry *cache, size_t slots,
                          size_t limit, litryn_inspection_outline *out, size_t *written,
                          size_t *calls, hb_draw_funcs_t *functions, bounds_sink *sink)
{
    if (!cache || !slots || (d->draw_count && !fonts))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t page = 0;
    for (size_t i = 0; i < d->exact_draws; ++i)
    {
        const litryn_text_display_page_records *records = litryn_text_display_seek(d, &page, i, 1);
        if (skip && skip[page])
        {
            /* Its outlines are never read, so never written: the whole page at once, its part
             * of the output untouched (a large story's taken pages cost no stores). */
            i = records->first_draw + records->draw_count - 1;
            continue;
        }
        if (skip_draws && skip_draws[i])
        {
            continue;
        }
        const litryn_text_draw drawn =
            litryn_text_display_page_draw(records, i - records->first_draw);
        const litryn_text_draw *draw = &drawn;
        const litryn_text_draw_style *style = &records->styles[drawn.style - records->first_style];
        const litryn_glyph_geometry_glyph *g = &draw->geometry;
        size_t at =
            litryn_hash_slot(g->face.value * UINT64_C(11400714819323198485) ^ g->glyph, slots - 1);
        while (cache[at].face && (cache[at].face != g->face.value || cache[at].glyph != g->glyph))
        {
            at = (at + 1) & (slots - 1);
        }
        entry *e = &cache[at];
        if (!e->face)
        {
            if (*calls == limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++*calls;
            e->face = g->face.value;
            e->glyph = g->glyph;
            sink->seen = false;
            /* A variable face's instance draws at its coordinates (font_resources.h). */
            hb_font_t *base = fonts[litryn_font_face_id(g->face.value) - 1], *font = NULL;
            TRY(litryn_font_opentype_instance(base, g->face.value, &font));
            bool ok = hb_font_draw_glyph_or_fail(font, g->glyph, functions, sink);
            litryn_font_opentype_release(base, font);
            if (sink->status != LITRYN_OK)
            {
                return sink->status;
            }
            if (sink->budget < 0)
            {
                return LITRYN_ERROR_LIMIT;
            }
            if (!ok)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (!sink->seen)
            {
                TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(g->face.value) - 1],
                                               g->glyph, &e->empty));
                if (!e->empty)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else
            {
                e->left = outward(sink->left, false);
                e->right = outward(sink->right, true);
                e->top = outward(sink->top, false);
                e->bottom = outward(sink->bottom, true);
            }
        }
        litryn_inspection_outline o = {.empty = e->empty || (*style).materialized_size == 0};
        if (!o.empty)
        {
            const litryn_i64 left = e->left;
            const litryn_i64 right = e->right;
            const litryn_i64 top = e->top;
            const litryn_i64 bottom = e->bottom;
            TRY(litryn_font_outline_coordinate(
                left, (*style).materialized_size, g->horizontal_scale_numerator,
                g->horizontal_scale_denominator, (*style).units_per_em, false, g->inline_origin,
                &o.left));
            TRY(litryn_font_outline_coordinate(
                right, (*style).materialized_size, g->horizontal_scale_numerator,
                g->horizontal_scale_denominator, (*style).units_per_em, true, g->inline_origin,
                &o.right));
            TRY(litryn_font_outline_coordinate(top, (*style).materialized_size, 1, 1,
                                               (*style).units_per_em, false, g->block_origin,
                                               &o.top));
            TRY(litryn_font_outline_coordinate(bottom, (*style).materialized_size, 1, 1,
                                               (*style).units_per_em, true, g->block_origin,
                                               &o.bottom));
            int64_t axes[4];
            litryn_result mapped = LITRYN_OK;
            if (litryn_text_draw_style_matrix(style, axes, &mapped))
            {
                /* Turned, or leaning (LANGUAGE §6): the hull of its corners mapped. */
                TRY(turned_hull(axes, g->inline_origin, g->block_origin, &o));
            }
            TRY(mapped);
        }
        if (!out)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        out[(*written)++] = o;
    }
    return LITRYN_OK;
}

litryn_result litryn_font_outline_bounds(litryn_allocator a, const litryn_text_display *display,
                                         litryn_font_outline_limits limits, litryn_vector *out,
                                         litryn_font_outline_work *work)
{
    return litryn_font_outline_bounds_pages(a, display, NULL, NULL, limits, out, NULL, work);
}

/* litryn_font_outline_bounds_pages with the skipped lines' draws marked (skip_draws, optional) and
 * the number of draws visited; `held` holds only theirs, in draw order. */
static litryn_result bounds_visiting(litryn_allocator a, const litryn_text_display_view *view,
                                     const bool *skip, const bool *skip_draws, size_t drawn,
                                     bool held, litryn_font_outline_limits limits,
                                     litryn_vector *out, litryn_font_outline_work *work)
{
    const litryn_text_display_view d = *view;
    size_t unique = limits.unique_glyphs;
    size_t storage = limits.storage_bytes;
    size_t faces = litryn_font_resources_count(d.resources);
    /* The cache holds the distinct glyphs met, at most one per draw visited. */
    size_t slots = 2;
    size_t maximum = drawn < unique ? drawn : unique;
    while (slots / 2 < maximum)
    {
        if (slots > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    if (faces > storage / sizeof(hb_font_t *))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t used = faces * sizeof(hb_font_t *);
    if (slots > (storage - used) / sizeof(entry))
    {
        return LITRYN_ERROR_LIMIT;
    }
    used += slots * sizeof(entry);
    const size_t outlines = held ? drawn : d.draw_count;
    size_t output_capacity = outlines ? 1 : 0;
    while (output_capacity < outlines)
    {
        if (output_capacity > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        output_capacity *= 2;
    }
    if (output_capacity > (storage - used) / sizeof(litryn_inspection_outline))
    {
        return LITRYN_ERROR_LIMIT;
    }
    hb_font_t **fonts = NULL;
    entry *cache = NULL;
    litryn_vector result = {0};
    size_t calls = 0, written = 0;
    TRY(litryn_vector_init(&result, a, sizeof(litryn_inspection_outline),
                           _Alignof(litryn_inspection_outline)));
    litryn_result s = litryn_vector_reserve(&result, outlines);
    if (s == LITRYN_OK && faces)
    {
        s = litryn_allocate(a, faces * sizeof(*fonts), _Alignof(hb_font_t *), (void **)&fonts);
    }
    if (fonts)
    {
        memset(fonts, 0, faces * sizeof(*fonts));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, slots * sizeof(*cache), _Alignof(entry), (void **)&cache);
    }
    if (cache)
    {
        memset(cache, 0, slots * sizeof(*cache));
    }
    for (size_t i = 0; s == LITRYN_OK && i < faces; ++i)
    {
        litryn_font_resource r;
        s = litryn_font_resources_get(d.resources, d.resource_namespace, i + 1, &r);
        if (s == LITRYN_OK)
        {
            s = litryn_font_opentype_open(&r, &fonts[i]);
        }
    }
    hb_draw_funcs_t *functions = NULL;
    bounds_sink sink = {
        .budget = limits.provider_work, .limit = limits.segments, .status = LITRYN_OK};
    if (s == LITRYN_OK)
    {
        functions = hb_draw_funcs_create();
        if (!functions || hb_draw_funcs_is_immutable(functions))
        {
            s = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        else
        {
            hb_draw_funcs_set_move_to_func(functions, move_to, NULL, NULL);
            hb_draw_funcs_set_line_to_func(functions, move_to, NULL, NULL);
            hb_draw_funcs_set_quadratic_to_func(functions, quadratic_to, NULL, NULL);
            hb_draw_funcs_set_cubic_to_func(functions, cubic_to, NULL, NULL);
            hb_draw_funcs_set_close_path_func(functions, close_path, NULL, NULL);
            hb_draw_funcs_set_get_budget_remaining_func(functions, remaining, NULL, NULL);
            hb_draw_funcs_make_immutable(functions);
            s = emit(&d, skip, skip_draws, fonts, cache, slots, unique, result.data, &written,
                     &calls, functions, &sink);
            s = s == LITRYN_OK && held && written != drawn ? LITRYN_ERROR_INVALID_ARGUMENT : s;
        }
    }
    hb_draw_funcs_destroy(functions);
    if (fonts)
    {
        for (size_t i = 0; i < faces; ++i)
        {
            hb_font_destroy(fonts[i]);
        }
    }
    litryn_deallocate(a, fonts, faces * sizeof(*fonts), _Alignof(hb_font_t *));
    litryn_deallocate(a, cache, slots * sizeof(*cache), _Alignof(entry));
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&result);
        return s;
    }
    result.length = outlines;
    *out = result;
    *work = (litryn_font_outline_work){
        .calls = calls,
        .segments = sink.segments,
        .storage_bytes = used + output_capacity * sizeof(litryn_inspection_outline),
        .provider_work = limits.provider_work - sink.budget};
    return LITRYN_OK;
}

litryn_result litryn_font_outline_bounds_pages(litryn_allocator a,
                                               const litryn_text_display *display, const bool *skip,
                                               const bool *skip_lines,
                                               litryn_font_outline_limits limits,
                                               litryn_vector *out, litryn_vector *lines,
                                               litryn_font_outline_work *work)
{
    if (!limits.unique_glyphs || !limits.storage_bytes || !limits.segments ||
        limits.provider_work <= 0 || !out || !work)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    litryn_text_display_reader d_read = litryn_text_display_read(&d);
    bool *skip_draws = NULL; /* The skipped lines' draws. */
    if (skip_lines && d.exact_draws)
    {
        TRY(litryn_allocate(a, d.exact_draws * sizeof(bool), _Alignof(bool), (void **)&skip_draws));
        memset(skip_draws, 0, d.exact_draws * sizeof(bool));
    }
    litryn_result s = LITRYN_OK;
    for (size_t p = 0; s == LITRYN_OK && skip_draws && p < d.exact_pages; ++p)
    {
        if ((skip && skip[p]) || !litryn_text_display_page_exact(&d, p))
        {
            continue; /* None of its draws is read. */
        }
        const litryn_glyph_geometry_page page = litryn_text_display_page_at(&d, p);
        for (size_t l = page.first_line; l < page.first_line + page.line_count; ++l)
        {
            if (!skip_lines[l])
            {
                continue;
            }
            const litryn_glyph_geometry_line line = litryn_text_display_read_line(&d_read, l);
            if (line.first_glyph > d.exact_draws ||
                line.glyph_count > d.exact_draws - line.first_glyph)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            memset(skip_draws + line.first_glyph, 1, line.glyph_count * sizeof(bool));
        }
    }
    /* The draws visited: a pending page's have no records and no outlines, and neither a skipped
     * page's nor a skipped line's are read. */
    size_t drawn = 0;
    for (size_t p = 0; s == LITRYN_OK && p < d.exact_pages; ++p)
    {
        const litryn_text_display_page_records *r = litryn_text_display_records_at(&d, p);
        if (skip && skip[p])
        {
            continue;
        }
        if (r->first_draw > d.exact_draws || r->draw_count > d.exact_draws - r->first_draw)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        size_t skipped = 0;
        for (size_t i = 0; skip_draws && i < r->draw_count; ++i)
        {
            skipped += skip_draws[r->first_draw + i];
        }
        drawn += r->draw_count - skipped;
    }
    litryn_vector starts = {0};
    if (s == LITRYN_OK && lines)
    {
        /* Where each line's outlines start among those held: its draws follow the last visited
         * line's, as the lines partition the draws in order; a line not visited holds none. */
        s = litryn_vector_init(&starts, a, sizeof(litryn_u32), _Alignof(litryn_u32));
        s = s == LITRYN_OK ? litryn_vector_reserve(&starts, d.exact_lines) : s;
        size_t at = 0, draw = 0;
        litryn_u32 *start = starts.data;
        for (size_t p = 0; s == LITRYN_OK && p < d.exact_pages; ++p)
        {
            const size_t first = litryn_text_display_page_at(&d, p).first_line;
            const size_t count = litryn_text_display_page_at(&d, p).line_count;
            if (first > d.exact_lines || count > d.exact_lines - first)
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
                break;
            }
            /* A pending page's lines hold none and it has no draws; nor do a skipped page's, whose
             * draws they partition (each line checked where its display built it). */
            const litryn_text_display_page_lines *e = &d.page_lines[p];
            if (count && (e->pending || (skip && skip[p])))
            {
                const size_t glyphs =
                    e->pending ? 0 : litryn_text_display_records_at(&d, p)->draw_count;
                if (e->glyph != draw || glyphs > d.exact_draws - draw)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                memset(start + first, 0xff, count * sizeof(*start));
                draw += glyphs;
                continue;
            }
            for (size_t l = first; l < first + count; ++l)
            {
                const litryn_glyph_geometry_line line = litryn_text_display_read_line(&d_read, l);
                const bool visited = !(skip && skip[p]) && !(skip_lines && skip_lines[l]);
                if (line.first_glyph != draw || line.glyph_count > d.exact_draws - draw ||
                    at >= UINT32_MAX)
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                start[l] = visited ? (litryn_u32)at : UINT32_MAX;
                draw += line.glyph_count;
                at += visited ? line.glyph_count : 0;
            }
        }
        starts.length = s == LITRYN_OK ? d.exact_lines : 0;
    }
    if (s == LITRYN_OK)
    {
        s = bounds_visiting(a, &d, skip, skip_draws, drawn, lines != NULL, limits, out, work);
    }
    litryn_deallocate(a, skip_draws, skip_draws ? d.exact_draws * sizeof(bool) : 0, _Alignof(bool));
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&starts);
        return s;
    }
    if (lines)
    {
        *lines = starts;
    }
    return LITRYN_OK;
}
