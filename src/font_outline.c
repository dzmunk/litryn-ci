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
    litryn_u64 q = 0;
    litryn_u64 rest = 0;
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
    const int64_t us[2] = {o->left - x, o->right - x};
    const int64_t vs[2] = {o->top - y, o->bottom - y};
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = 0; k < 4; ++k)
    {
        const int64_t u = us[k & 1];
        const int64_t v = vs[k >> 1];
        int64_t a;
        int64_t b;
        int64_t c;
        int64_t d;
        litryn_result r = turn_part(axes[0], u, &a);
        r = r == LITRYN_OK ? turn_part(-axes[2], v, &b) : r;
        r = r == LITRYN_OK ? turn_part(axes[1], u, &c) : r;
        r = r == LITRYN_OK ? turn_part(axes[3], v, &d) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
        const int64_t px = a - b;
        const int64_t py = c + d;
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

/* What the outlines are made with: the faces' fonts, the glyphs met (`slots` of them, a power of
 * two; at most `limit` queried) and the provider's sink. */
typedef struct outliner
{
    hb_font_t **fonts;
    size_t faces;
    entry *cache;
    size_t slots, limit, calls;
    hb_draw_funcs_t *functions;
    bounds_sink sink;
} outliner;

/* A glyph's outline in design units, asked of the provider the first time the glyph is met. */
static litryn_result glyph_entry(outliner *x, const litryn_glyph_geometry_glyph *g, entry **out)
{
    const size_t slots = x->slots;
    size_t at =
        litryn_hash_slot(g->face.value * UINT64_C(11400714819323198485) ^ g->glyph, slots - 1);
    while (x->cache[at].face &&
           (x->cache[at].face != g->face.value || x->cache[at].glyph != g->glyph))
    {
        at = (at + 1) & (slots - 1);
    }
    entry *e = &x->cache[at];
    *out = e;
    if (e->face)
    {
        return LITRYN_OK;
    }
    if (x->calls == x->limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    ++x->calls;
    e->face = g->face.value;
    e->glyph = g->glyph;
    bounds_sink *sink = &x->sink;
    sink->seen = false;
    /* A variable face's instance draws at its coordinates (font_resources.h). */
    hb_font_t *base = x->fonts[litryn_font_face_id(g->face.value) - 1];
    hb_font_t *font = NULL;
    TRY(litryn_font_opentype_instance(base, g->face.value, &font));
    const bool ok = hb_font_draw_glyph_or_fail(font, g->glyph, x->functions, sink);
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
        TRY(litryn_font_opentype_empty(base, g->glyph, &e->empty));
        return e->empty ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    e->left = outward(sink->left, false);
    e->right = outward(sink->right, true);
    e->top = outward(sink->top, false);
    e->bottom = outward(sink->bottom, true);
    return LITRYN_OK;
}

static litryn_result draw_outline(outliner *x, const litryn_text_draw *draw,
                                  const litryn_text_draw_style *style,
                                  litryn_inspection_outline *out)
{
    const litryn_glyph_geometry_glyph *g = &draw->geometry;
    entry *e = NULL;
    TRY(glyph_entry(x, g, &e));
    litryn_inspection_outline o = {.empty = e->empty || style->materialized_size == 0,
                                   .lacks = (g->face.value & LITRYN_TYPESETTING_FACE_LACKS) &&
                                            !g->glyph};
    if (!o.empty)
    {
        TRY(litryn_font_outline_coordinate(e->left, style->materialized_size,
                                           g->horizontal_scale_numerator,
                                           g->horizontal_scale_denominator, style->units_per_em,
                                           false, g->inline_origin, &o.left));
        TRY(litryn_font_outline_coordinate(e->right, style->materialized_size,
                                           g->horizontal_scale_numerator,
                                           g->horizontal_scale_denominator, style->units_per_em,
                                           true, g->inline_origin, &o.right));
        TRY(litryn_font_outline_coordinate(e->top, style->materialized_size, 1, 1,
                                           style->units_per_em, false, g->block_origin, &o.top));
        TRY(litryn_font_outline_coordinate(e->bottom, style->materialized_size, 1, 1,
                                           style->units_per_em, true, g->block_origin, &o.bottom));
        int64_t axes[4];
        litryn_result mapped = LITRYN_OK;
        if (litryn_text_draw_style_matrix(style, axes, &mapped))
        {
            /* Turned, or leaning (LANGUAGE §6): the hull of its corners mapped. */
            TRY(turned_hull(axes, g->inline_origin, g->block_origin, &o));
        }
        TRY(mapped);
    }
    *out = o;
    return LITRYN_OK;
}

/* The outlines of the lines' draws, in order, into `out`. */
static litryn_result emit(outliner *x, const litryn_text_display_view *d,
                          const litryn_vector *lines, litryn_inspection_outline *out)
{
    litryn_text_display_reader d_read = litryn_text_display_read(d);
    const litryn_inspection_line *built = lines->data;
    for (size_t k = 0; k < lines->length; ++k)
    {
        const litryn_glyph_geometry_line line =
            litryn_text_display_read_line(&d_read, built[k].line);
        const litryn_text_display_page_records *records =
            litryn_text_display_records_at(d, line.page);
        const size_t first = line.first_glyph - records->first_draw;
        for (size_t i = 0; i < line.glyph_count; ++i)
        {
            const litryn_text_draw draw = litryn_text_display_page_draw(records, first + i);
            TRY(draw_outline(x, &draw, &records->styles[draw.style - records->first_style],
                             &out[built[k].outline + i]));
        }
    }
    return LITRYN_OK;
}

/* How many draws the lines have, where each is an exact line whose outlines start after those of
 * the lines before it. */
static litryn_result drawn_by(const litryn_text_display_view *d, const litryn_vector *lines,
                              size_t *drawn)
{
    litryn_text_display_reader d_read = litryn_text_display_read(d);
    const litryn_inspection_line *built = lines->data;
    *drawn = 0;
    for (size_t k = 0; k < lines->length; ++k)
    {
        if (!litryn_text_display_line_exact(d, built[k].line) || built[k].outline != *drawn ||
            (k && built[k].line <= built[k - 1].line))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_glyph_geometry_line line =
            litryn_text_display_read_line(&d_read, built[k].line);
        const litryn_text_display_page_records *records =
            litryn_text_display_records_at(d, line.page);
        const size_t first = line.first_glyph - records->first_draw;
        if (first > records->draw_count || line.glyph_count > records->draw_count - first)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        *drawn += line.glyph_count;
    }
    return LITRYN_OK;
}

static litryn_result outliner_open(outliner *x, litryn_allocator a,
                                   const litryn_text_display_view *d)
{
    if (x->faces)
    {
        TRY(litryn_allocate(a, x->faces * sizeof(hb_font_t *), _Alignof(hb_font_t *),
                            (void **)&x->fonts));
        memset(x->fonts, 0, x->faces * sizeof(hb_font_t *));
    }
    TRY(litryn_allocate(a, x->slots * sizeof(entry), _Alignof(entry), (void **)&x->cache));
    memset(x->cache, 0, x->slots * sizeof(entry));
    for (size_t i = 0; i < x->faces; ++i)
    {
        litryn_font_resource r;
        TRY(litryn_font_resources_get(d->resources, d->resource_namespace, i + 1, &r));
        TRY(litryn_font_opentype_open(&r, &x->fonts[i]));
    }
    x->functions = hb_draw_funcs_create();
    if (!x->functions || hb_draw_funcs_is_immutable(x->functions))
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_draw_funcs_set_move_to_func(x->functions, move_to, NULL, NULL);
    hb_draw_funcs_set_line_to_func(x->functions, move_to, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(x->functions, quadratic_to, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(x->functions, cubic_to, NULL, NULL);
    hb_draw_funcs_set_close_path_func(x->functions, close_path, NULL, NULL);
    hb_draw_funcs_set_get_budget_remaining_func(x->functions, remaining, NULL, NULL);
    hb_draw_funcs_make_immutable(x->functions);
    return LITRYN_OK;
}

static void outliner_close(outliner *x, litryn_allocator a)
{
    hb_draw_funcs_destroy(x->functions);
    for (size_t i = 0; x->fonts && i < x->faces; ++i)
    {
        hb_font_destroy(x->fonts[i]);
    }
    litryn_deallocate(a, x->fonts, x->faces * sizeof(hb_font_t *), _Alignof(hb_font_t *));
    litryn_deallocate(a, x->cache, x->slots * sizeof(entry), _Alignof(entry));
}

litryn_result litryn_font_outline_bounds(litryn_allocator a, const litryn_text_display *display,
                                         const litryn_vector *lines,
                                         litryn_font_outline_limits limits, litryn_vector *out,
                                         litryn_font_outline_work *work)
{
    if (!limits.unique_glyphs || !limits.storage_bytes || !limits.segments ||
        limits.provider_work <= 0 || !lines || !out || !work ||
        (lines->length && lines->element_size != sizeof(litryn_inspection_line)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_view d;
    TRY(litryn_text_display_get(display, &d));
    size_t drawn = 0;
    TRY(drawn_by(&d, lines, &drawn));
    /* The cache holds the distinct glyphs met, at most one per draw. */
    outliner x = {
        .faces = litryn_font_resources_count(d.resources),
        .slots = 2,
        .limit = limits.unique_glyphs,
        .sink = {.budget = limits.provider_work, .limit = limits.segments, .status = LITRYN_OK}};
    while (x.slots / 2 < (drawn < x.limit ? drawn : x.limit))
    {
        if (x.slots > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        x.slots *= 2;
    }
    const size_t storage = limits.storage_bytes;
    if (x.faces > storage / sizeof(hb_font_t *))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t used = x.faces * sizeof(hb_font_t *);
    if (x.slots > (storage - used) / sizeof(entry))
    {
        return LITRYN_ERROR_LIMIT;
    }
    used += x.slots * sizeof(entry);
    if (drawn > (storage - used) / sizeof(litryn_inspection_outline))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector result = {0};
    TRY(litryn_vector_init(&result, a, sizeof(litryn_inspection_outline),
                           _Alignof(litryn_inspection_outline)));
    litryn_result s = litryn_vector_reserve_exact(&result, drawn);
    s = s == LITRYN_OK ? outliner_open(&x, a, &d) : s;
    s = s == LITRYN_OK ? emit(&x, &d, lines, result.data) : s;
    outliner_close(&x, a);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&result);
        return s;
    }
    result.length = drawn;
    *out = result;
    *work = (litryn_font_outline_work){.calls = x.calls,
                                       .segments = x.sink.segments,
                                       .storage_bytes =
                                           used + drawn * sizeof(litryn_inspection_outline),
                                       .provider_work = limits.provider_work - x.sink.budget};
    return LITRYN_OK;
}
