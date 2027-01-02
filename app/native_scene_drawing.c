/* Placed SVG drawings as native paint: their text shaped, set on paths and decorated. */
#include "effect_raster.h"
#include "glyph_geometry.h"
#include "integer_ratio.h"
#include "native_scene_internal.h"
#include "page_geometry.h"
#include "turn_map.h"
#include "typesetting_harfbuzz.h"
#include "utf8.h"
#include <math.h>
#include <string.h>

#if LITRYN_NATIVE_RASTER

/* Room for one window rectangle (five segments) that stays where it is for the scene's life. */
static litryn_result window_rectangle(litryn_native_scene *s, litryn_path_segment **out)
{
    if (!s->windows.length || s->window_used == WINDOW_BLOCK)
    {
        TRY(litryn_vector_reserve(&s->windows, s->windows.length + 1));
        void *block = NULL;
        TRY(litryn_allocate(s->allocator, (size_t)WINDOW_BLOCK * 5 * sizeof(litryn_path_segment),
                            _Alignof(litryn_path_segment), &block));
        litryn_path_segment *kept = block;
        const litryn_result appended = litryn_vector_append(&s->windows, &kept, 1);
        if (appended != LITRYN_OK)
        {
            litryn_deallocate(s->allocator, block,
                              (size_t)WINDOW_BLOCK * 5 * sizeof(litryn_path_segment),
                              _Alignof(litryn_path_segment));
            return appended;
        }
        s->window_used = 0;
    }
    litryn_path_segment *const *blocks = s->windows.data;
    *out = blocks[s->windows.length - 1] + 5 * s->window_used++;
    return LITRYN_OK;
}

/* A placed SVG's run as its shaper sets it: its glyphs and the face's units per em. */
typedef struct run_glyphs
{
    litryn_vector glyphs; /* litryn_typesetting_shaper_glyph */
    litryn_u32 upem;
    litryn_typesetting_script script; /* The run's one script (svg_shape). */
} run_glyphs;

static litryn_result run_emit(void *sink, const litryn_typesetting_shaper_glyph *glyphs,
                              size_t count, litryn_u32 upem, litryn_u32 capabilities)
{
    (void)capabilities;
    run_glyphs *g = sink;
    g->upem = upem;
    return litryn_vector_append(&g->glyphs, glyphs, count);
}

/* A placed SVG's run of text as the document sets its own text: the declared face the
 * graph found for it (litryn_publishing_svg_face), resolved and shaped by the document's own font
 * provider and shaper, one left-to-right run of one script on one line. Its bytes are shaped in
 * pieces from each of `breaks` (`count` offsets, ascending, the first zero) to the next, each
 * piece alone, their glyphs appended to `shaped` with clusters from the run's start; *face the
 * face, *set whether the face sets the run (a character it has no glyph for, text of right-to-left
 * or of more than one script do not). */
static litryn_result svg_shape(paint_stream *t, const litryn_svg_drawing *d,
                               const litryn_svg_item *it, const size_t *breaks, size_t count,
                               run_glyphs *shaped, litryn_typesetting_font *face, bool *set)
{
    litryn_native_scene *s = t->s;
    const litryn_publishing_view *model = t->model;
    size_t row = SIZE_MAX;
    litryn_publishing_svg_face(model->fonts, model->font_count, d->text + it->family_first,
                               it->family_length, it->weight, it->italic, &row);
    REQUIRE(row != SIZE_MAX); /* The graph admits only runs a declared face sets (svg_faces). */
    const litryn_publishing_font *font = &model->fonts[row];
    const unsigned char *utf8 = (const unsigned char *)d->text + it->text_first;
    const size_t length = it->text_length;
    *set = false;
    *face = (litryn_typesetting_font){0};
    TRY(charge(s, length));
    litryn_vector scalars;
    litryn_vector codepoints;
    TRY(litryn_vector_init(&scalars, s->allocator, sizeof(litryn_typesetting_display_scalar),
                           _Alignof(litryn_typesetting_display_scalar)));
    litryn_result r =
        litryn_vector_init(&codepoints, s->allocator, sizeof(litryn_u32), _Alignof(litryn_u32));
    litryn_utf8_decoder decoder = {.valid = true};
    size_t start = 0;
    for (size_t i = 0; r == LITRYN_OK && i < length; ++i)
    {
        if (litryn_utf8_decode_byte(&decoder, utf8[i]))
        {
            const litryn_typesetting_display_scalar scalar = {litryn_utf8_decoded_scalar(&decoder),
                                                              start, i + 1 - start};
            r = litryn_vector_append(&scalars, &scalar, 1);
            r = r == LITRYN_OK ? litryn_vector_append(&codepoints, &scalar.value, 1) : r;
            start = i + 1;
        }
        r = r == LITRYN_OK && !decoder.valid ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    REQUIRE(r != LITRYN_OK || start == length); /* The reader keeps UTF-8. */
    litryn_typesetting_script script = {{0}};
    bool single = false;
    r = r == LITRYN_OK
            ? litryn_typesetting_line_script(codepoints.data, codepoints.length, &script, &single)
            : r;
    shaped->script = script;
    /* Letters spaced apart take no optional ligature (CSS Text 3 §8.2); a cluster the face forms
     * whole (a conjunct, a base and its marks, a required ligature) stays one, and kerning stays.
     */
    const litryn_u64 optional = UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_LIGA |
                                UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_CLIG |
                                UINT64_C(1) << LITRYN_TYPOGRAPHY_FEATURE_DLIG;
    const litryn_typesetting_key key = {
        .family = {.length = font->family_length},
        .weight = font->weight == 700 ? LITRYN_TYPOGRAPHY_BOLD : LITRYN_TYPOGRAPHY_NORMAL_WEIGHT,
        .style = font->italic ? LITRYN_TYPOGRAPHY_ITALIC : LITRYN_TYPOGRAPHY_NORMAL_STYLE,
        .features_off = it->letter_spacing ? optional : 0};
    if (r == LITRYN_OK && single)
    {
        const litryn_typesetting_font_request request = {.key = key,
                                                         .family = font->family,
                                                         .utf8 = utf8,
                                                         .logical_length = length,
                                                         .display_scalars = scalars.data,
                                                         .domain = LITRYN_TYPESETTING_DISPLAY,
                                                         .scalar_count = scalars.length};
        r = litryn_font_opentype_resolve(s->fonts, &request, face);
        /* A face that is not the one the run asks sets none of it. */
        face->found = face->found &&
                      !(face->face.value &
                        (LITRYN_TYPESETTING_FACE_STANDS_IN | LITRYN_TYPESETTING_FACE_NEAREST |
                         LITRYN_TYPESETTING_FACE_UNKNOWN_FAMILY | LITRYN_TYPESETTING_FACE_LACKS));
    }
    bool accepted = single && face->found;
    for (size_t k = 0; r == LITRYN_OK && accepted && k < count; ++k)
    {
        const size_t from = breaks[k];
        const size_t to = k + 1 < count ? breaks[k + 1] : length;
        REQUIRE(from < to && to <= length && (k || !from));
        const size_t was = shaped->glyphs.length;
        litryn_typesetting_harfbuzz_context hb = {.allocator = s->allocator};
        const litryn_typesetting_shape_request request = {.utf8 = utf8 + from,
                                                          .domain = LITRYN_TYPESETTING_DISPLAY,
                                                          .logical_length = to - from,
                                                          .context_length = to - from,
                                                          .beginning = true,
                                                          .ending = true,
                                                          .key = key,
                                                          .family = font->family,
                                                          .face = face->face,
                                                          .font_token = face->token,
                                                          .direction = LITRYN_TYPESETTING_LTR,
                                                          .script = script};
        r = litryn_typesetting_harfbuzz_shape(&hb, &request, run_emit, shaped, &accepted);
        litryn_typesetting_shaper_glyph *glyphs = shaped->glyphs.data;
        for (size_t g = was; r == LITRYN_OK && g < shaped->glyphs.length; ++g)
        {
            glyphs[g].cluster_start += from;
        }
    }
    *set = single && face->found && accepted && shaped->upem && shaped->upem <= UINT32_MAX / 2;
    if (r == LITRYN_OK && *set && !s->faces)
    {
        const litryn_font_resources *resources = litryn_font_opentype_resources(s->fonts);
        const litryn_text_display_view faces = {.resources = resources,
                                                .resource_namespace =
                                                    litryn_font_resources_namespace(resources)};
        r = litryn_text_svg_outlines_open(s->allocator, &faces, &s->faces);
    }
    litryn_vector_destroy(&codepoints);
    litryn_vector_destroy(&scalars);
    return r;
}

/* A glyph's outline (`outline`, scratch) through the map that sets it at `size` in user units
 * from its origin (x, y), widened by widen[0] / widen[1] (NULL or zero: not), turned by `axes`
 * (NULL upright), appended to `kept`. */
static litryn_result svg_glyph(paint_stream *t, litryn_u64 face, litryn_u32 glyph, int64_t size,
                               litryn_u32 upem, const litryn_u64 *widen, const int64_t *axes,
                               int64_t x, int64_t y, litryn_vector *outline, litryn_vector *kept)
{
    const bool wide = widen && widen[1];
    static const size_t points[] = {1, 1, 2, 3, 0};
    TRY(charge(t->s, 1));
    outline->length = 0;
    TRY(litryn_text_svg_glyph_outline(t->s->faces, face, glyph, outline));
    litryn_affine map;
    TRY(litryn_effect_glyph_map(size, upem, wide ? widen[0] : 1, wide ? widen[1] : 1, axes, x, y,
                                &map));
    const litryn_path_segment *p = outline->data;
    for (size_t q = 0; q < outline->length; ++q)
    {
        litryn_path_segment seg = {.verb = p[q].verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t c = 0; c < points[seg.verb]; ++c)
        {
            TRY(litryn_affine_apply(&map, p[q].x[c], p[q].y[c], &seg.x[c], &seg.y[c]));
        }
        TRY(litryn_vector_append(kept, &seg, 1));
    }
    return LITRYN_OK;
}

static litryn_result svg_gradient(litryn_native_scene *s, const litryn_svg_drawing *d,
                                  const litryn_svg_gradient *g, litryn_text_svg_gradient *out);

/* A run's outlines (`kept`) as one filled record (non-zero) in the drawing's user units, in the
 * run's colour, inside the drawing's scopes, kept for the scene's life
 * (litryn_native_scene.outlines); nothing for none. */
static litryn_result svg_record(paint_stream *t, const litryn_svg_drawing *d,
                                const litryn_svg_item *it, litryn_vector *kept, size_t source,
                                bool k100)
{
    litryn_native_scene *s = t->s;
    litryn_text_svg_graphic paint = {.source = source,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .path = kept->data,
                                     .path_count = kept->length};
    int64_t extent[4];
    if (!kept->length || !litryn_path_bounds(kept->data, kept->length, extent))
    {
        return LITRYN_OK;
    }
    TRY(litryn_vector_reserve(&s->outlines, s->outlines.length + 1));
    TRY(litryn_vector_append(&s->outlines, kept, 1)); /* Reserved: it owns the segments now. */
    *kept = (litryn_vector){0};
    paint.right = extent[2];
    paint.bottom = extent[3];
    for (size_t c = 0; c < 3; ++c)
    {
        paint.rgb[c] = it->rgb[c];
    }
    if (k100 && !it->gradient.count && !it->rgb[0] && !it->rgb[1] && !it->rgb[2])
    {
        paint.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
    }
    /* A gradient fill, its geometry in user units as a shape's (paint_drawing_items). */
    TRY(svg_gradient(s, d, &it->gradient, &paint.gradient));
    if (!it->stroked)
    {
        return it->unfilled ? LITRYN_OK : litryn_native_scene_stream_add(t, &paint);
    }
    /* Stroked: filled (unless unfilled), then stroked as a shape is, each at its own opacity. */
    for (unsigned pass = it->unfilled ? 1u : 0u; pass < 2; ++pass)
    {
        const int64_t opacity = pass ? it->stroke_opacity : it->fill_opacity;
        const litryn_text_svg_scope scope = {.matrix = litryn_affine_identity(),
                                             .opacity = opacity};
        const bool scoped = opacity < LITRYN_AFFINE_ONE;
        litryn_text_svg_graphic g = paint;
        if (pass)
        {
            g.outlined = true;
            g.stroke = it->width;
            g.cap = it->cap;
            g.join = it->join;
            g.miter = it->miter;
            TRY(litryn_native_scene_hold_dash(s, it->dash_count ? d->dashes + it->dash_first : NULL,
                                              it->dash_count, &g));
            for (size_t c = 0; c < 3; ++c)
            {
                g.rgb[c] = it->stroke_rgb[c];
            }
            g.gradient = (litryn_text_svg_gradient){0};
            g.ink = (litryn_ink){0};
            if (k100 && !it->stroke_rgb[0] && !it->stroke_rgb[1] && !it->stroke_rgb[2])
            {
                g.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
            }
        }
        TRY(scoped ? stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope) : LITRYN_OK);
        TRY(litryn_native_scene_stream_add(t, &g));
        TRY(scoped ? stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL) : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* A placed SVG's run of text standing at its own x and y: shaped whole (svg_shape);
 * each glyph's outline through the map that sets it at the run's size (font-size in user units)
 * from its anchor, its pen position the exact sum of the advances before it, rounded once. The
 * outlines are one record (svg_record), so the screen and the PDF paint the same. A run the face
 * cannot set refuses at the image (3115), never drawn with another glyph or dropped. */
static litryn_result svg_run(paint_stream *t, const litryn_svg_drawing *d,
                             const litryn_svg_item *it, size_t source, bool k100,
                             litryn_authored_origin at)
{
    litryn_native_scene *s = t->s;
    if (!s->fonts)
    {
        return litryn_native_scene_effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT);
    }
    litryn_vector kept;
    litryn_vector outline;
    run_glyphs shaped = {0};
    TRY(litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&shaped.glyphs, s->allocator,
                                            sizeof(litryn_typesetting_shaper_glyph),
                                            _Alignof(litryn_typesetting_shaper_glyph))
                       : r;
    litryn_typesetting_font face = {0};
    bool set = false;
    const size_t whole = 0;
    r = r == LITRYN_OK ? svg_shape(t, d, it, &whole, 1, &shaped, &face, &set) : r;
    /* The run's whole advance, which its anchor takes a part of, and each glyph's pen. */
    const litryn_typesetting_shaper_glyph *glyphs = shaped.glyphs.data;
    int64_t total = 0;
    for (size_t k = 0; r == LITRYN_OK && set && k < shaped.glyphs.length; ++k)
    {
        const int64_t a = glyphs[k].x_advance;
        r = (a >= 0 && total <= INT64_MAX / 8 - a) || (a < 0 && total >= INT64_MIN / 8 - a)
                ? LITRYN_OK
                : LITRYN_ERROR_LIMIT;
        total += r == LITRYN_OK ? a : 0;
    }
    int64_t pen[2] = {0, 0};
    for (size_t k = 0; r == LITRYN_OK && set && k < shaped.glyphs.length; ++k)
    {
        const litryn_typesetting_shaper_glyph *g = &glyphs[k];
        const int64_t bound = INT64_MAX / 16;
        r = g->glyph <= UINT32_MAX && g->x_offset > -bound && g->x_offset < bound &&
                    g->y_offset > -bound && g->y_offset < bound && g->y_advance > -bound &&
                    g->y_advance < bound && pen[1] > -bound && pen[1] < bound
                ? r
                : LITRYN_ERROR_LIMIT;
        /* Its origin: the anchor, less the part of the whole advance its text-anchor takes (none,
         * half or all), plus its pen and offset; y up in the face, down in user units. */
        int64_t dx = 0;
        int64_t dy = 0;
        r = r == LITRYN_OK ? litryn_layout_scale_design(2 * (pen[0] + g->x_offset) -
                                                            (int64_t)it->anchor * total,
                                                        it->size, 2 * shaped.upem, &dx)
                           : r;
        r = r == LITRYN_OK
                ? litryn_layout_scale_design(pen[1] + g->y_offset, it->size, shaped.upem, &dy)
                : r;
        r = r == LITRYN_OK &&
                    ((dx >= 0 && it->x <= INT64_MAX - dx) || (dx < 0 && it->x >= INT64_MIN - dx)) &&
                    ((dy <= 0 && it->y <= INT64_MAX + dy) || (dy > 0 && it->y >= INT64_MIN + dy))
                ? svg_glyph(t, face.face.value, (litryn_u32)g->glyph, it->size, shaped.upem, NULL,
                            NULL, it->x + dx, it->y - dy, &outline, &kept)
            : r == LITRYN_OK ? LITRYN_ERROR_LIMIT
                             : r;
        pen[0] += g->x_advance;
        pen[1] += g->y_advance;
    }
    r = r == LITRYN_OK && !set
            ? litryn_native_scene_effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT)
            : r;
    r = r == LITRYN_OK ? svg_record(t, d, it, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&shaped.glyphs);
    return r;
}

/* The scalar whose UTF-8 starts at utf8[b] (valid: the reader keeps UTF-8). */
static litryn_u32 utf8_scalar_at(const unsigned char *utf8, size_t b)
{
    const unsigned char lead = utf8[b];
    if (lead < 0x80u)
    {
        return lead;
    }
    const size_t length = lead < 0xE0u ? 2 : lead < 0xF0u ? 3 : 4;
    litryn_u32 v = lead & (0x7Fu >> length);
    for (size_t k = 1; k < length; ++k)
    {
        v = v << 6 | (utf8[b + k] & 0x3Fu);
    }
    return v;
}

/* Whether a character inside a cluster stands apart from the cluster's first (`base`): it has an
 * x or y of its own, a dx or dy that moves it, or another turn. */
static bool svg_place_apart(const litryn_svg_place *base, const litryn_svg_place *p)
{
    const bool turn =
        (base->set & 16u) != (p->set & 16u) ||
        ((p->set & 16u) && (base->turn[0] != p->turn[0] || base->turn[1] != p->turn[1]));
    return (p->set & 3u) || ((p->set & 4u) && p->dx) || ((p->set & 8u) && p->dy) || turn;
}

/* A positioned text's glyph (svg_text): its run's item, its face and glyph, where its origin
 * stands in user units once its chunk is anchored, and its turn (rotate), if any. On a textPath
 * (`path`, one past its index in the drawing's paths) those are along and across the path until
 * svg_on_path sets the glyph on it, `at` its cluster's place and `mid` its cluster's advance
 * midpoint along the path; `after`, a glyph of a run after a textPath and in its chunk, that
 * path's; `hidden`, a glyph off its open path; `bent_count` segments from `bent_first` of the
 * layout's `bent`, a glyph bent along its path (method="stretch"), else none. */
typedef struct svg_placed
{
    size_t item;
    litryn_u64 face;
    litryn_u32 glyph, upem;
    int64_t size, x, y;
    bool turned, hidden;
    int64_t axes[4];
    size_t path, after, bent_first, bent_count;
    int64_t at[2], mid;
    /* The least and greatest x its advance reaches, its cluster's number in the text, and its
     * horizontal scale (lengthAdjust="spacingAndGlyphs"), numerator and denominator; zero 1/1. */
    int64_t reach[2];
    size_t cluster;
    litryn_u64 widen[2];
    /* Its x advance in design units, and for a glyph bent along its path (`celled`) the bounds
     * of its glyph cell bent with it, user units (svg_text_box). */
    int64_t advance, cell[4];
    bool celled;
    /* Its x offset from its pen position in design units, and the letter- and word-spacing after
     * it in user units (svg_spaced): what a decoration spans (svg_decoration). */
    int64_t offset, spacing;
    /* Whether its run's script is Han, Hiragana, Katakana, Bopomofo or Hangul, where a
     * decoration skips no ink under text-decoration-skip-ink: auto (svg_band_keep). */
    bool cjk;
    /* A bent glyph's line x that stands at the path's start (its cluster's midpoint less how far
     * along the path it stands), at user units times 2^scale (svg_bend). */
    int64_t bend_left;
} svg_placed;

/* A placed SVG's positioned texts as svg_text lays them out: their glyphs (svg_placed), the
 * outlines of those bent along a path, and the scope's maps from user units onto the page, the
 * innermost last, which give a path the scale it is flattened at (svg_scale). */
typedef struct svg_layout
{
    litryn_vector placed, bent, maps, chunks;
    /* The text's bounding box, the union of its glyph cells (svg_text_box), user units, for a
     * text one of whose runs is filled with a box gradient (`boxed`). */
    int64_t box[4];
    bool boxed;
    bool want_box; /* The box asked for whatever the runs' paint (a decoration's box gradient). */
    int scale;     /* The text's paths at user units times 2^scale (svg_on_path). */
} svg_layout;

/* A text chunk of a positioned text (SVG 2 §11.10.2): its glyphs from `first`, the x of its first
 * character and the text-anchor of its first character's run. */
typedef struct svg_chunk
{
    size_t first;
    int64_t start;
    unsigned char anchor;
} svg_chunk;

/* A glyph's places along x moved by `shift`. */
static litryn_result svg_glyph_shift(svg_placed *g, int64_t shift)
{
    int64_t *moved[5] = {&g->x, &g->at[0], &g->mid, &g->reach[0], &g->reach[1]};
    for (size_t m = 0; m < 5; ++m)
    {
        if ((shift >= 0 && *moved[m] > INT64_MAX - shift) ||
            (shift < 0 && *moved[m] < INT64_MIN - shift))
        {
            return LITRYN_ERROR_LIMIT;
        }
        *moved[m] += shift;
    }
    return LITRYN_OK;
}

/* A chunk's glyphs [c->first, end) moved by its anchor (SVG 2 §11.5.2 "Apply anchoring") over the
 * least and greatest x its glyphs' advances reach: start, its least x at its start; middle, their
 * mean (floored); end, its greatest. */
static litryn_result svg_chunk_shift(svg_placed *placed, size_t end, const svg_chunk *c)
{
    if (c->first >= end)
    {
        return LITRYN_OK;
    }
    int64_t low = INT64_MAX;
    int64_t high = INT64_MIN;
    for (size_t k = c->first; k < end; ++k)
    {
        for (size_t m = 0; m < 2; ++m)
        {
            low = placed[k].reach[m] < low ? placed[k].reach[m] : low;
            high = placed[k].reach[m] > high ? placed[k].reach[m] : high;
        }
    }
    int64_t reach = low;
    if (c->anchor == 1)
    {
        const int64_t odd = low % 2 + high % 2;
        reach = low / 2 + high / 2 + (odd >= 0 ? odd / 2 : (odd - 1) / 2);
    }
    else if (c->anchor == 2)
    {
        reach = high;
    }
    if ((reach < 0 && c->start > INT64_MAX + reach) || (reach > 0 && c->start < INT64_MIN + reach))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const int64_t shift = c->start - reach;
    for (size_t k = c->first; k < end; ++k)
    {
        TRY(svg_glyph_shift(&placed[k], shift));
    }
    return LITRYN_OK;
}

/* A positioned text (litryn_svg_item.place_count, SVG 2 §11.5 and §11.10): its runs from item
 * `first` (its `start`) to the next text's, laid out together into `placed` (svg_placed), each run
 * at its own item. The current text position starts at (0, 0); each cluster's first character's
 * place sets it (x, y: a new chunk) and moves it (dx, dy), and its glyphs stand from there, each
 * at the exact sum of the advances since the last character placed, rounded once, the position
 * moving on by the advances; a character inside a cluster standing apart from its first
 * (svg_place_apart: a ligature's second letter given x) is shaped apart from those before it, as
 * browsers do, and a mark's own place is not read: it stands with its base. Rotate turns each glyph
 * about its origin by its cluster's first character's angle. Each chunk is then moved by its
 * text-anchor about its first character's place after its dx. A run the face cannot set refuses at
 * the image (3115). */
/* The spacing after a cluster whose characters start at `chars` (`left` bytes to its run's end):
 * its run's letter-spacing, and its word-spacing too after a space or no-break space (CSS Text 3
 * §8), added to *x (the line's origin, so every place after it moves) and to the reach of the run's
 * last glyph placed (item `k`), so a chunk's anchor counts it, as browsers count it. */
static litryn_result svg_spaced(litryn_vector *placed, size_t k, const litryn_svg_item *it,
                                const unsigned char *chars, size_t left, int64_t *x)
{
    const bool space = chars[0] == ' ' || (left > 1 && chars[0] == 0xC2u && chars[1] == 0xA0u);
    const int64_t gap = it->letter_spacing;
    const int64_t word = space ? it->word_spacing : 0;
    const int64_t bound = INT64_MAX / 8;
    if (gap <= -bound || gap >= bound || word <= -bound || word >= bound || *x <= -bound ||
        *x >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *x += gap + word;
    svg_placed *last = placed->length ? (svg_placed *)placed->data + placed->length - 1 : NULL;
    if (last && last->item == k && last->reach[1] > -bound && last->reach[1] < bound)
    {
        last->reach[1] += gap + word;
        last->spacing += gap + word;
    }
    return LITRYN_OK;
}

static litryn_result svg_on_path(paint_stream *t, const litryn_svg_drawing *d, svg_layout *layout,
                                 int scale, bool *refused);
static litryn_result svg_fit(const litryn_svg_drawing *d, svg_layout *layout);

/* A placed glyph's cell (SVG 2 §8.10's glyph cell): its advance wide from its origin, from its
 * face's ascent above its baseline to its descent below, its four corners set through the map its
 * outline is set through (turned, widened, at its place), user units, in the order a rectangle's
 * outline takes them. */
static litryn_result svg_cell_corners(paint_stream *t, const svg_placed *g, int64_t out[4][2])
{
    litryn_typesetting_face_metrics m;
    TRY(litryn_font_opentype_face_metrics(t->s->fonts, (litryn_typesetting_face){.value = g->face},
                                          &m));
    const int64_t bound = INT64_C(1) << 30;
    if (g->advance <= -bound || g->advance >= bound || m.ascent >= bound || m.descent >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool wide = g->widen[1] != 0;
    litryn_affine map;
    TRY(litryn_effect_glyph_map(g->size, g->upem, wide ? g->widen[0] : 1, wide ? g->widen[1] : 1,
                                g->turned ? g->axes : NULL, g->x, g->y, &map));
    /* Design units, y up, Q31.32. */
    const int64_t xs[4] = {0, g->advance, g->advance, 0};
    const int64_t ys[4] = {m.ascent, m.ascent, -m.descent, -m.descent};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(litryn_affine_apply(&map, xs[k] * (INT64_C(1) << 32), ys[k] * (INT64_C(1) << 32),
                                &out[k][0], &out[k][1]));
    }
    return LITRYN_OK;
}

/* The bounding box of a positioned text (SVG 2 §8.10, "the union of the glyph cells"): each glyph
 * not hidden its cell (svg_cell_corners), a glyph bent along its path its cell bent with it
 * (`celled`); none for a text without a glyph shown. Into layout->box, layout->boxed false for
 * none. */
static litryn_result svg_text_box(paint_stream *t, svg_layout *layout)
{
    const svg_placed *p = layout->placed.data;
    int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    for (size_t k = 0; k < layout->placed.length; ++k)
    {
        const svg_placed *g = &p[k];
        if (g->hidden)
        {
            continue;
        }
        int64_t corner[4][2] = {{g->cell[0], g->cell[1]},
                                {g->cell[2], g->cell[1]},
                                {g->cell[2], g->cell[3]},
                                {g->cell[0], g->cell[3]}};
        if (!g->celled)
        {
            TRY(svg_cell_corners(t, g, corner));
        }
        for (size_t c = 0; c < 4; ++c)
        {
            box[0] = corner[c][0] < box[0] ? corner[c][0] : box[0];
            box[1] = corner[c][1] < box[1] ? corner[c][1] : box[1];
            box[2] = corner[c][0] > box[2] ? corner[c][0] : box[2];
            box[3] = corner[c][1] > box[3] ? corner[c][1] : box[3];
        }
    }
    layout->boxed = box[0] <= box[2];
    memcpy(layout->box, box, sizeof(box));
    return LITRYN_OK;
}

static litryn_result svg_text(paint_stream *t, const litryn_svg_drawing *d, size_t first,
                              svg_layout *layout, int scale, litryn_authored_origin at,
                              bool *refused)
{
    litryn_native_scene *s = t->s;
    litryn_vector *placed = &layout->placed;
    placed->length = 0;
    layout->bent.length = 0;
    size_t before = 0; /* The run before's path. */
    size_t after = 0;  /* The path a chunk goes on after. */
    *refused = false;
    litryn_vector breaks;
    litryn_vector index_of = {0};
    litryn_vector starts = {0};
    run_glyphs shaped = {0};
    TRY(litryn_vector_init(&breaks, s->allocator, sizeof(size_t), _Alignof(size_t)));
    litryn_result r =
        litryn_vector_init(&shaped.glyphs, s->allocator, sizeof(litryn_typesetting_shaper_glyph),
                           _Alignof(litryn_typesetting_shaper_glyph));
    r = r == LITRYN_OK
            ? litryn_vector_init(&index_of, s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&starts, s->allocator, sizeof(bool), _Alignof(bool))
                       : r;
    int64_t cur[2] = {0, 0}; /* The current text position, user units. */
    svg_chunk chunk = {0};
    bool fresh = true; /* No glyph of the chunk placed yet. */
    size_t clusters = 0;
    bool boxed = layout->want_box; /* Its box is needed (svg_text_box). */
    layout->chunks.length = 0;
    for (size_t k = first; r == LITRYN_OK && k < d->item_count; ++k)
    {
        const litryn_svg_item *it = &d->items[k];
        if (it->kind != LITRYN_SVG_TEXT_RUN)
        {
            continue;
        }
        if (k > first && (it->start || !it->place_count))
        {
            break;
        }
        REQUIRE(it->place_first <= d->place_count &&
                it->place_count <= d->place_count - it->place_first && it->path <= d->path_count &&
                it->box_gradient <= d->gradient_count);
        boxed |= it->box_gradient != 0;
        after = !it->path && before ? before : after;
        before = it->path;
        const litryn_svg_place *places = d->places + it->place_first;
        const unsigned char *utf8 = (const unsigned char *)d->text + it->text_first;
        /* Each character's first byte, and its scalar index by byte. */
        size_t scalars = 0;
        index_of.length = 0;
        for (size_t b = 0; r == LITRYN_OK && b < it->text_length; ++b)
        {
            r = litryn_vector_append(&index_of, &scalars, 1);
            scalars += (utf8[b] & 0xC0u) != 0x80u;
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        REQUIRE(scalars == it->place_count);
        const size_t *index_at = index_of.data; /* A byte's character. */
        /* Where its grapheme clusters start: letter-spacing goes between them (CSS Text 3 §8). */
        starts.length = 0;
        r = litryn_vector_reserve(&starts, it->text_length);
        starts.length = r == LITRYN_OK ? it->text_length : 0;
        r = r == LITRYN_OK ? litryn_typesetting_grapheme_starts(utf8, it->text_length, starts.data)
                           : r;
        if (r != LITRYN_OK)
        {
            break;
        }
        const bool *grapheme = starts.data;
        /* Shaped whole, then again in pieces where a cluster holds a character, not a mark, with
         * a place of its own past its first. */
        litryn_typesetting_font face = {0};
        bool set = false;
        breaks.length = 0;
        const size_t zero = 0;
        r = litryn_vector_append(&breaks, &zero, 1);
        shaped.glyphs.length = 0;
        r = r == LITRYN_OK ? svg_shape(t, d, it, &zero, 1, &shaped, &face, &set) : r;
        for (int pass = 0; r == LITRYN_OK && set && pass < 2; ++pass)
        {
            const litryn_typesetting_shaper_glyph *g = shaped.glyphs.data;
            bool split = false;
            for (size_t q = 0; r == LITRYN_OK && q < shaped.glyphs.length; ++q)
            {
                const size_t from = g[q].cluster_start;
                size_t to = it->text_length;
                for (size_t n = q + 1; n < shaped.glyphs.length; ++n)
                {
                    if (g[n].cluster_start != from)
                    {
                        to = g[n].cluster_start;
                        break;
                    }
                }
                size_t index = index_at[from];
                for (size_t b = from; b < to; ++b)
                {
                    if ((utf8[b] & 0xC0u) == 0x80u)
                    {
                        continue;
                    }
                    if (b > from && svg_place_apart(&places[index_at[from]], &places[index]) &&
                        !litryn_typesetting_harfbuzz_mark(utf8_scalar_at(utf8, b)))
                    {
                        const size_t *have = breaks.data;
                        bool known = false;
                        for (size_t m = 0; m < breaks.length; ++m)
                        {
                            known |= have[m] == b;
                        }
                        r = known ? r : litryn_vector_append(&breaks, &b, 1);
                        split |= !known;
                    }
                    ++index;
                }
            }
            if (!split || pass)
            {
                break;
            }
            size_t *have = breaks.data;
            for (size_t m = 1; m < breaks.length; ++m)
            {
                for (size_t n = m; n > 0 && have[n - 1] > have[n]; --n)
                {
                    const size_t swap = have[n];
                    have[n] = have[n - 1];
                    have[n - 1] = swap;
                }
            }
            shaped.glyphs.length = 0;
            r = svg_shape(t, d, it, breaks.data, breaks.length, &shaped, &face, &set);
        }
        if (r == LITRYN_OK && !set)
        {
            *refused = true;
            break;
        }
        /* Place each glyph. */
        const litryn_typesetting_shaper_glyph *g = shaped.glyphs.data;
        static const char cjk_scripts[5][4] = {{'H', 'a', 'n', 'i'},
                                               {'H', 'i', 'r', 'a'},
                                               {'K', 'a', 'n', 'a'},
                                               {'B', 'o', 'p', 'o'},
                                               {'H', 'a', 'n', 'g'}};
        bool cjk = false;
        for (size_t c = 0; c < 5; ++c)
        {
            cjk |= !memcmp(shaped.script.tag, cjk_scripts[c], 4);
        }
        int64_t origin[2] = {cur[0], cur[1]}; /* Where the pen counts from. */
        int64_t pen[2] = {0, 0};
        size_t cluster = SIZE_MAX;
        bool turned = false;
        int64_t axes[4] = {0};
        int64_t place_at[2] = {0, 0};
        int64_t place_mid = 0;
        for (size_t q = 0; r == LITRYN_OK && q < shaped.glyphs.length; ++q)
        {
            const int64_t bound = INT64_MAX / 16;
            r = g[q].glyph <= UINT32_MAX && g[q].x_offset > -bound && g[q].x_offset < bound &&
                        g[q].y_offset > -bound && g[q].y_offset < bound &&
                        g[q].x_advance > -bound && g[q].x_advance < bound &&
                        g[q].y_advance > -bound && g[q].y_advance < bound && pen[0] > -bound &&
                        pen[0] < bound && pen[1] > -bound && pen[1] < bound
                    ? r
                    : LITRYN_ERROR_LIMIT;
            if (r == LITRYN_OK && g[q].cluster_start != cluster)
            {
                /* letter-spacing after the cluster before where a grapheme cluster ends there
                 * (not after a half form inside a conjunct), word-spacing too after a space. */
                r = cluster == SIZE_MAX || !grapheme[g[q].cluster_start]
                        ? r
                        : svg_spaced(placed, k, it, utf8 + cluster, it->text_length - cluster,
                                     &origin[0]);
                cluster = g[q].cluster_start;
                REQUIRE(cluster < it->text_length);
                const litryn_svg_place *p = &places[index_at[cluster]];
                int64_t moved[2];
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[0], it->size, shaped.upem, &moved[0])
                        : r;
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &moved[1])
                        : r;
                if (r == LITRYN_OK && (p->set & 15u))
                {
                    /* The position so far, then this character's own. */
                    cur[0] = origin[0] + moved[0];
                    cur[1] = origin[1] - moved[1];
                    if (p->set & 3u)
                    {
                        after = 0;
                        if (placed->length)
                        {
                            r = litryn_vector_append(&layout->chunks, &chunk, 1);
                        }
                        chunk = (svg_chunk){.first = placed->length, .anchor = it->anchor};
                        fresh = true;
                    }
                    cur[0] = p->set & 1u ? p->x : cur[0];
                    cur[1] = p->set & 2u ? p->y : cur[1];
                    cur[0] += p->set & 4u ? p->dx : 0;
                    cur[1] += p->set & 8u ? p->dy : 0;
                    /* A chunk is anchored at its first character's place, after its dx. */
                    chunk.start = p->set & 3u ? cur[0] : chunk.start;
                    origin[0] = cur[0];
                    origin[1] = cur[1];
                    pen[0] = pen[1] = 0;
                }
                if (r == LITRYN_OK && placed->length == chunk.first && fresh && !(p->set & 3u))
                {
                    /* The text's first chunk starts where its first character stands. */
                    chunk.start = origin[0];
                    chunk.anchor = it->anchor;
                }
                turned = (p->set & 16u) != 0;
                if (turned)
                {
                    axes[0] = p->turn[0];
                    axes[1] = p->turn[1];
                    axes[2] = -p->turn[1];
                    axes[3] = p->turn[0];
                }
                /* The cluster's place and its advance's midpoint (a textPath's glyphs stand by
                 * it), half its advance truncated toward zero. */
                int64_t advance = 0;
                int64_t from = 0;
                int64_t to = 0;
                int64_t down = 0;
                for (size_t n = q; n < shaped.glyphs.length && g[n].cluster_start == cluster; ++n)
                {
                    r = g[n].x_advance > -bound && g[n].x_advance < bound && advance > -bound &&
                                advance < bound
                            ? r
                            : LITRYN_ERROR_LIMIT;
                    advance += r == LITRYN_OK ? g[n].x_advance : 0;
                }
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[0], it->size, shaped.upem, &from)
                        : r;
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[0] + advance, it->size, shaped.upem, &to)
                        : r;
                r = r == LITRYN_OK
                        ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &down)
                        : r;
                place_at[0] = origin[0] + from;
                place_at[1] = origin[1] - down;
                place_mid = place_at[0] + (to - from) / 2;
                ++clusters;
            }
            int64_t dx = 0;
            int64_t dy = 0;
            int64_t ahead = 0;
            r = r == LITRYN_OK
                    ? litryn_layout_scale_design(pen[0] + g[q].x_offset, it->size, shaped.upem, &dx)
                    : r;
            r = r == LITRYN_OK
                    ? litryn_layout_scale_design(pen[1] + g[q].y_offset, it->size, shaped.upem, &dy)
                    : r;
            r = r == LITRYN_OK ? litryn_layout_scale_design(pen[0] + g[q].x_advance, it->size,
                                                            shaped.upem, &ahead)
                               : r;
            if (r != LITRYN_OK)
            {
                break;
            }
            int64_t here = 0;
            r = litryn_layout_scale_design(pen[0], it->size, shaped.upem, &here);
            const int64_t left = origin[0] + here;
            const int64_t right = origin[0] + ahead;
            fresh = false;
            const svg_placed glyph = {.item = k,
                                      .face = face.face.value,
                                      .glyph = (litryn_u32)g[q].glyph,
                                      .upem = shaped.upem,
                                      .size = it->size,
                                      .x = origin[0] + dx,
                                      .y = origin[1] - dy,
                                      .turned = turned,
                                      .axes = {axes[0], axes[1], axes[2], axes[3]},
                                      .path = it->path,
                                      .after = it->path ? 0 : after,
                                      .at = {place_at[0], place_at[1]},
                                      .mid = place_mid,
                                      .reach = {left, right},
                                      .cluster = clusters,
                                      .advance = g[q].x_advance,
                                      .offset = g[q].x_offset,
                                      .cjk = cjk};
            r = r == LITRYN_OK ? litryn_vector_append(placed, &glyph, 1) : r;
            pen[0] += g[q].x_advance;
            pen[1] += g[q].y_advance;
        }
        /* The position after the run, after its last cluster's spacing. */
        r = r == LITRYN_OK && cluster != SIZE_MAX
                ? svg_spaced(placed, k, it, utf8 + cluster, it->text_length - cluster, &origin[0])
                : r;
        int64_t moved[2] = {0, 0};
        r = r == LITRYN_OK ? litryn_layout_scale_design(pen[0], it->size, shaped.upem, &moved[0])
                           : r;
        r = r == LITRYN_OK ? litryn_layout_scale_design(pen[1], it->size, shaped.upem, &moved[1])
                           : r;
        cur[0] = origin[0] + moved[0];
        cur[1] = origin[1] - moved[1];
    }
    /* textLength, then each chunk anchored (SVG 2 §11.5.2's order). */
    r = r == LITRYN_OK && !*refused ? litryn_vector_append(&layout->chunks, &chunk, 1) : r;
    r = r == LITRYN_OK && !*refused && d->fit_count ? svg_fit(d, layout) : r;
    const svg_chunk *chunks = layout->chunks.data;
    for (size_t c = 0; r == LITRYN_OK && !*refused && c < layout->chunks.length; ++c)
    {
        const size_t end = c + 1 < layout->chunks.length ? chunks[c + 1].first : placed->length;
        r = svg_chunk_shift(placed->data, end, &chunks[c]);
    }
    layout->boxed = boxed; /* Asked: svg_on_path bends the cells too. */
    layout->scale = scale;
    r = r == LITRYN_OK && !*refused && d->path_count ? svg_on_path(t, d, layout, scale, refused)
                                                     : r;
    r = r == LITRYN_OK && !*refused && boxed ? svg_text_box(t, layout) : r;
    if (*refused)
    {
        placed->length = 0; /* None of a text one of whose runs is refused is drawn. */
    }
    r = r == LITRYN_OK && *refused
            ? litryn_native_scene_effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT)
            : r;
    litryn_vector_destroy(&starts);
    litryn_vector_destroy(&index_of);
    litryn_vector_destroy(&shaped.glyphs);
    litryn_vector_destroy(&breaks);
    return r;
}

/* The fit at `level` (litryn_svg_item.fit) of a placed glyph's run, and the fit of a deeper level
 * it is in (a resolved descendant at that level, SVG 2 §11.5.2), zero for none. */
static size_t fit_of(const litryn_svg_drawing *d, const svg_placed *g, size_t level, size_t *deeper)
{
    const litryn_svg_item *it = &d->items[g->item];
    *deeper = 0;
    for (size_t l = level + 1; l < 3 && !*deeper; ++l)
    {
        *deeper = it->fit[l];
    }
    return it->fit[level];
}

/* textLength (SVG 2 §11.5.2 "Apply 'textLength' attribute"), its innermost elements first: for
 * each element with one, over its glyphs, a and b the least and greatest x their advances reach and
 * delta the length less b - a. lengthAdjust="spacing": its units (its clusters, a descendant with a
 * textLength of its own counting as one, as SVG says it is treated) after the first each move by
 * delta / (units - 1) more than the one before, truncated, its last by delta exactly; characters
 * after it are not moved, as SVG has it. "spacingAndGlyphs": each x from a scaled about a by
 * length / (b - a), and each glyph widened by that ratio. Before chunks are anchored. */
static litryn_result svg_fit(const litryn_svg_drawing *d, svg_layout *layout)
{
    svg_placed *p = layout->placed.data;
    const size_t n = layout->placed.length;
    for (size_t level = 3; level-- > 0;)
    {
        for (size_t i = 0; i < n;)
        {
            size_t deeper = 0;
            const size_t fit = fit_of(d, &p[i], level, &deeper);
            size_t j = i + 1;
            while (j < n && fit_of(d, &p[j], level, &deeper) == fit)
            {
                ++j;
            }
            if (!fit)
            {
                i = j;
                continue;
            }
            REQUIRE(fit <= d->fit_count);
            const litryn_svg_fit *f = &d->fits[fit - 1];
            int64_t a = INT64_MAX;
            int64_t b = INT64_MIN;
            size_t units = 0;
            size_t last_key = SIZE_MAX;
            size_t last_deeper = SIZE_MAX;
            for (size_t k = i; k < j; ++k)
            {
                for (size_t m = 0; m < 2; ++m)
                {
                    a = p[k].reach[m] < a ? p[k].reach[m] : a;
                    b = p[k].reach[m] > b ? p[k].reach[m] : b;
                }
                (void)fit_of(d, &p[k], level, &deeper);
                const size_t key = deeper ? deeper : p[k].cluster;
                units += key != last_key || (deeper != 0) != (last_deeper != 0);
                last_key = key;
                last_deeper = deeper;
            }
            if (b - a > INT64_MAX / 4 || f->length > INT64_MAX / 4)
            {
                return LITRYN_ERROR_LIMIT;
            }
            const int64_t span = b - a;
            const int64_t delta = f->length - span;
            if (f->glyphs && span > 0)
            {
                for (size_t k = i; k < j; ++k)
                {
                    int64_t *xs[5] = {&p[k].x, &p[k].at[0], &p[k].mid, &p[k].reach[0],
                                      &p[k].reach[1]};
                    for (size_t m = 0; m < 5; ++m)
                    {
                        const int64_t from = *xs[m] - a;
                        const litryn_u64 magnitude =
                            from < 0 ? 0 - (litryn_u64)from : (litryn_u64)from;
                        litryn_u64 q = 0;
                        litryn_u64 rem = 0;
                        TRY(litryn_integer_product_ratio(magnitude, (litryn_u64)f->length,
                                                         (litryn_u64)span, &q, &rem));
                        if (q > (litryn_u64)INT64_MAX / 4)
                        {
                            return LITRYN_ERROR_LIMIT;
                        }
                        *xs[m] = a + (from < 0 ? -(int64_t)q : (int64_t)q);
                    }
                    /* Widened by length / span on top of any inner widening. */
                    litryn_u64 num = p[k].widen[1] ? p[k].widen[0] : 1;
                    litryn_u64 den = p[k].widen[1] ? p[k].widen[1] : 1;
                    litryn_u64 q = 0;
                    litryn_u64 rem = 0;
                    TRY(litryn_integer_product_ratio(num, (litryn_u64)f->length, 1, &q, &rem));
                    num = q;
                    TRY(litryn_integer_product_ratio(den, (litryn_u64)span, 1, &q, &rem));
                    den = q;
                    while (num > UINT32_MAX || den > UINT32_MAX)
                    {
                        num = (num + 1) / 2;
                        den = (den + 1) / 2;
                    }
                    p[k].widen[0] = num;
                    p[k].widen[1] = den ? den : 1;
                }
            }
            else if (!f->glyphs && units > 1)
            {
                const int64_t step = delta / (int64_t)(units - 1);
                size_t unit = 0;
                last_key = SIZE_MAX;
                last_deeper = SIZE_MAX;
                for (size_t k = i; k < j; ++k)
                {
                    (void)fit_of(d, &p[k], level, &deeper);
                    const size_t key = deeper ? deeper : p[k].cluster;
                    unit += k > i && (key != last_key || (deeper != 0) != (last_deeper != 0));
                    last_key = key;
                    last_deeper = deeper;
                    TRY(svg_glyph_shift(&p[k], unit + 1 == units ? delta : step * (int64_t)unit));
                }
            }
            i = j;
        }
    }
    return LITRYN_OK;
}

/* v times 2^scale: a left shift, or for a negative scale a division rounded toward negative
 * infinity; LIMIT past +-2^62. */
static litryn_result svg_scaled(int64_t v, int scale, int64_t *out)
{
    REQUIRE(scale > -63 && scale < 63);
    if (scale >= 0)
    {
        const int64_t most = INT64_C(1) << (62 - scale);
        if (v >= most || v <= -most)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *out = v * (INT64_C(1) << scale);
        return LITRYN_OK;
    }
    const int64_t unit = INT64_C(1) << -scale;
    *out = v / unit - (v % unit < 0 ? 1 : 0);
    return LITRYN_OK;
}

/* The power of two a path in user units is flattened at (svg_on_path): user units times 2^scale
 * stand within a factor of two of the page's inches, from the largest part of the linear map
 * from user units onto the page (`map`), so the flattener's tolerance and grid, which are in
 * inches, are true on paper while lengths along the path keep their user-space ratios (SVG 2
 * measures a textPath in its text's user units, whatever map follows). */
static int svg_scale(const litryn_affine *map)
{
    const int64_t parts[4] = {map->a, map->b, map->c, map->d};
    uint64_t most = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        const uint64_t m = parts[k] < 0 ? 0 - (uint64_t)parts[k] : (uint64_t)parts[k];
        most = m > most ? m : most;
    }
    int bit = 0;
    while (bit < 63 && most >> (bit + 1))
    {
        ++bit;
    }
    return most ? bit - 32 : 0;
}

/* One textPath's path (litryn_svg_text_path) at user units times 2^scale: its chords (each
 * subpath's from its own start, their lengths running on across a move, which takes no length,
 * SVG 1.1 §10.13.2), its length, whether it is one closed subpath, its start offset and the end
 * point its text after it goes on from, in user units (the reversed path's end, its start, for
 * side="right"). A path flattening refuses (a point past the grid) is *refused. */
typedef struct svg_path_state
{
    size_t path; /* One past its index; zero for none read. */
    litryn_vector chords;
    int64_t length, offset, end[2];
    bool closed;
} svg_path_state;

static litryn_result svg_path_read(paint_stream *t, const litryn_svg_drawing *d, size_t path,
                                   int scale, svg_path_state *out, bool *refused)
{
    const litryn_svg_text_path *tp = &d->paths[path - 1];
    REQUIRE(tp->first <= d->segment_count && tp->count <= d->segment_count - tp->first);
    out->path = path;
    out->chords.length = 0;
    out->length = 0;
    out->closed = false;
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector scaled;
    TRY(litryn_vector_init(&scaled, t->s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = charge(t->s, tp->count);
    for (size_t k = 0; r == LITRYN_OK && k < tp->count; ++k)
    {
        const litryn_path_segment *from = &d->segments[tp->first + k];
        litryn_path_segment seg = {.verb = from->verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t c = 0; r == LITRYN_OK && c < points[seg.verb]; ++c)
        {
            r = svg_scaled(from->x[c], scale, &seg.x[c]);
            r = r == LITRYN_OK ? svg_scaled(from->y[c], scale, &seg.y[c]) : r;
        }
        r = r == LITRYN_OK ? litryn_vector_append(&scaled, &seg, 1) : r;
    }
    const litryn_path_segment *segs = scaled.data;
    size_t subpaths = 0;
    for (size_t k = 0; r == LITRYN_OK && k < scaled.length;)
    {
        size_t end = k + 1;
        while (end < scaled.length && segs[end].verb != LITRYN_PATH_MOVE)
        {
            ++end;
        }
        const size_t was = out->chords.length;
        int64_t length = 0;
        bool closed = false;
        r = litryn_path_chords(segs + k, end - k, SIZE_MAX, 0, 0, &out->chords, &length, &closed);
        litryn_path_chord *c = out->chords.data;
        for (size_t m = was; r == LITRYN_OK && m < out->chords.length; ++m)
        {
            r = c[m].start <= INT64_MAX / 2 - out->length ? r : LITRYN_ERROR_LIMIT;
            c[m].start += r == LITRYN_OK ? out->length : 0;
        }
        r = r == LITRYN_OK && length > INT64_MAX / 2 - out->length ? LITRYN_ERROR_LIMIT : r;
        out->length += r == LITRYN_OK ? length : 0;
        out->closed = closed;
        subpaths += out->chords.length > was;
        k = end;
    }
    out->closed = out->closed && subpaths == 1;
    litryn_vector_destroy(&scaled);
    if (r == LITRYN_ERROR_LIMIT || r == LITRYN_ERROR_INVALID_ARGUMENT)
    {
        *refused = true; /* Past the flattener's grid: refused at the image (3115). */
        return LITRYN_OK;
    }
    TRY(r);
    if (tp->percent)
    {
        TRY(litryn_turn_product(tp->offset, out->length, &out->offset));
    }
    else
    {
        TRY(svg_scaled(tp->offset, scale, &out->offset));
    }
    const litryn_path_chord *c = out->chords.data;
    const size_t n = out->chords.length;
    out->end[0] = out->end[1] = 0;
    if (n)
    {
        TRY(svg_scaled(tp->right ? c[0].x0 : c[n - 1].x1, -scale, &out->end[0]));
        TRY(svg_scaled(tp->right ? c[0].y0 : c[n - 1].y1, -scale, &out->end[1]));
    }
    return LITRYN_OK;
}

/* An outline `in` (user units, set on the line unbent: x along it, y across it) bent onto the
 * textPath read in `state` as a stretched glyph's is (method="stretch"), the line's x `left` (at
 * user units times 2^scale) at the path's start, appended to `out` in user units; `in` is left
 * scaled. */
static litryn_result svg_bend(const svg_path_state *state, const litryn_svg_text_path *tp,
                              int scale, int64_t left, litryn_path_segment *in, size_t count,
                              litryn_vector *out)
{
    const litryn_publishing_path bend = {.start = 0,
                                         .end = state->length,
                                         .length = state->length,
                                         .reversed = tp->right,
                                         .align = LITRYN_PUBLISHING_PATH_BASELINE,
                                         .effect = LITRYN_PUBLISHING_PATH_RAINBOW};
    static const size_t points[] = {1, 1, 2, 3, 0};
    for (size_t k = 0; k < count; ++k)
    {
        for (size_t c = 0; c < points[in[k].verb]; ++c)
        {
            TRY(svg_scaled(in[k].x[c], scale, &in[k].x[c]));
            TRY(svg_scaled(in[k].y[c], scale, &in[k].y[c]));
        }
    }
    const size_t was = out->length;
    TRY(litryn_glyph_geometry_path_outline(&bend, state->chords.data, state->chords.length, left, 0,
                                           in, count, out));
    litryn_path_segment *q = (litryn_path_segment *)out->data + was;
    for (size_t k = 0; k < out->length - was; ++k)
    {
        for (size_t c = 0; c < points[q[k].verb]; ++c)
        {
            TRY(svg_scaled(q[k].x[c], -scale, &q[k].x[c]));
            TRY(svg_scaled(q[k].y[c], -scale, &q[k].y[c]));
        }
    }
    return LITRYN_OK;
}

/* A positioned text's glyphs on their textPaths (SVG 2 §11.8.3, "Position on path"), after its
 * chunks are anchored: a cluster whose advance midpoint `mid` plus the start offset lies off an
 * open path is hidden; on one closed subpath it is hidden past the length its anchor allows and
 * wraps (mid modulo the length). Otherwise, at the place that far along the path (from its end,
 * backwards, for side="right") with unit tangent t, its glyphs keep their offsets (u, v) from the
 * midpoint and the path, turned onto it: (tx u - ty v, ty u + tx v), the glyph turned by t after
 * its own rotate (method="align"); or each point of its outline (x, y) stands at the place x along
 * the path, y across it, as a path's paragraph box bends (litryn_glyph_geometry_path_outline,
 * method="stretch"). A run after a textPath, in its chunk, goes on from the path's end point: its
 * first character stands there. Lengths are taken at user units times 2^scale (svg_scale). */
static litryn_result svg_on_path(paint_stream *t, const litryn_svg_drawing *d, svg_layout *layout,
                                 int scale, bool *refused)
{
    litryn_native_scene *s = t->s;
    svg_path_state state = {0};
    TRY(litryn_vector_init(&state.chords, s->allocator, sizeof(litryn_path_chord),
                           _Alignof(litryn_path_chord)));
    litryn_vector outline;
    litryn_vector unbent;
    litryn_vector bent;
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&unbent, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&bent, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    int64_t shift[2] = {0, 0};
    bool shifting = false; /* A run after a path has its shift. */
    for (size_t g = 0; r == LITRYN_OK && !*refused && g < layout->placed.length; ++g)
    {
        svg_placed *p = (svg_placed *)layout->placed.data + g;
        const size_t path = p->path ? p->path : p->after;
        if (!path)
        {
            shifting = false;
            continue;
        }
        if (state.path != path)
        {
            r = svg_path_read(t, d, path, scale, &state, refused);
            if (r != LITRYN_OK || *refused)
            {
                break;
            }
        }
        if (!p->path)
        {
            /* After the path: its first character at the path's end point. */
            if (!shifting)
            {
                shift[0] = state.end[0] - p->at[0];
                shift[1] = state.end[1] - p->at[1];
                shifting = true;
            }
            p->x += shift[0];
            p->y += shift[1];
            continue;
        }
        shifting = false;
        const litryn_svg_text_path *tp = &d->paths[path - 1];
        const litryn_path_chord *chords = state.chords.data;
        const size_t count = state.chords.length;
        int64_t mid = 0;
        int64_t along = 0;
        int64_t u = 0;
        int64_t v = 0;
        r = svg_scaled(p->mid, scale, &mid);
        r = r == LITRYN_OK && mid <= INT64_MAX / 4 && mid >= -INT64_MAX / 4 &&
                    state.offset <= INT64_MAX / 4 && state.offset >= -INT64_MAX / 4
                ? r
                : LITRYN_ERROR_LIMIT;
        if (r != LITRYN_OK)
        {
            break;
        }
        along = mid + state.offset;
        const int64_t length = state.length;
        bool hidden = !count;
        if (!state.closed)
        {
            hidden = hidden || along < 0 || along > length;
        }
        else if (!hidden)
        {
            /* Start: [0, length]; middle: half the length either way; end: [-length, 0]. */
            const unsigned char anchor = d->items[p->item].anchor;
            const int64_t low = anchor == 0 ? 0 : anchor == 1 ? -(length / 2) : -length;
            hidden = mid < low || mid > low + length;
            along = length ? along % length : 0;
            along += along < 0 ? length : 0;
        }
        p->hidden = hidden;
        if (hidden)
        {
            continue;
        }
        const int64_t at = tp->right ? length - along : along;
        int64_t point[2] = {0, 0};
        int64_t turn[2] = {0, 0};
        r = litryn_path_place(chords, count, at, tp->right, point, turn);
        const int64_t axes[4] = {turn[0], turn[1], -turn[1], turn[0]};
        if (r == LITRYN_OK && tp->stretch)
        {
            /* Its outline where it stands along the path, unbent, then bent onto it: x stands at
             * x + along - mid, its midpoint where the cluster's stands. */
            p->bend_left = mid - along;
            unbent.length = 0;
            r = svg_glyph(t, p->face, p->glyph, p->size, p->upem, p->widen,
                          p->turned ? p->axes : NULL, p->x, p->y, &outline, &unbent);
            bent.length = 0;
            r = r == LITRYN_OK
                    ? svg_bend(&state, tp, scale, p->bend_left, unbent.data, unbent.length, &bent)
                    : r;
            p->bent_first = layout->bent.length;
            p->bent_count = bent.length;
            r = r == LITRYN_OK ? litryn_vector_append(&layout->bent, bent.data, bent.length) : r;
            if (r == LITRYN_OK && layout->boxed)
            {
                /* Its cell bent as its outline is, for the text's box (svg_text_box). */
                int64_t corner[4][2] = {{0}};
                r = svg_cell_corners(t, p, corner);
                litryn_path_segment cell[5] = {{.verb = LITRYN_PATH_MOVE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_LINE},
                                               {.verb = LITRYN_PATH_CLOSE}};
                for (size_t c = 0; c < 4; ++c)
                {
                    cell[c].x[0] = corner[c][0];
                    cell[c].y[0] = corner[c][1];
                }
                bent.length = 0;
                r = r == LITRYN_OK ? svg_bend(&state, tp, scale, p->bend_left, cell, 5, &bent) : r;
                p->celled = r == LITRYN_OK && litryn_path_bounds(bent.data, bent.length, p->cell);
            }
            continue;
        }
        /* Upright onto the path: its offset from the midpoint turned with it. */
        int64_t off[2] = {0, 0};
        r = r == LITRYN_OK ? svg_scaled(p->x - p->mid, scale, &u) : r;
        r = r == LITRYN_OK ? svg_scaled(p->y, scale, &v) : r;
        r = r == LITRYN_OK ? litryn_turn_apply(axes, u, v, off) : r;
        r = r == LITRYN_OK && point[0] <= INT64_MAX / 2 && point[0] >= -INT64_MAX / 2 &&
                    point[1] <= INT64_MAX / 2 && point[1] >= -INT64_MAX / 2 &&
                    off[0] <= INT64_MAX / 2 && off[0] >= -INT64_MAX / 2 &&
                    off[1] <= INT64_MAX / 2 && off[1] >= -INT64_MAX / 2
                ? r
            : r == LITRYN_OK ? LITRYN_ERROR_LIMIT
                             : r;
        r = r == LITRYN_OK ? svg_scaled(point[0] + off[0], -scale, &p->x) : r;
        r = r == LITRYN_OK ? svg_scaled(point[1] + off[1], -scale, &p->y) : r;
        if (r == LITRYN_OK)
        {
            int64_t turned[4] = {axes[0], axes[1], axes[2], axes[3]};
            if (p->turned)
            {
                /* Its own rotate first, then the path's turn. */
                r = litryn_turn_apply(axes, p->axes[0], p->axes[1], turned);
                r = r == LITRYN_OK ? litryn_turn_apply(axes, p->axes[2], p->axes[3], turned + 2)
                                   : r;
            }
            memcpy(p->axes, turned, sizeof(turned));
            p->turned = true;
        }
    }
    litryn_vector_destroy(&bent);
    litryn_vector_destroy(&unbent);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&state.chords);
    return r;
}

/* A positioned text's run at its item `k`: its glyphs placed by svg_text, from *next on, as one
 * record (svg_record); an unpainted run's only skipped, and a glyph hidden off its path. */
/* A run's or decoration's box gradient (litryn_svg_item.box_gradient) placed onto its text's box
 * of glyph cells (svg_text_box), into own->gradient or own->rgb; no fill without a box. A radial
 * one the box's map does not keep a circle refuses (3116, as a shape's), as does one past the
 * grid (3118). */
static litryn_result svg_box_paint(paint_stream *t, const litryn_svg_drawing *d,
                                   const svg_layout *layout, litryn_svg_item *own,
                                   litryn_authored_origin at)
{
    if (!own->box_gradient)
    {
        return LITRYN_OK;
    }
    REQUIRE(own->box_gradient <= d->gradient_count);
    bool none = !layout->boxed;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    const double box[4] = {
        (double)layout->box[0] / 4294967296.0, (double)layout->box[1] / 4294967296.0,
        (double)layout->box[2] / 4294967296.0, (double)layout->box[3] / 4294967296.0};
    litryn_result r = LITRYN_OK;
    if (layout->boxed && !litryn_svg_gradient_place(&d->gradients[own->box_gradient - 1], d->stops,
                                                    box, &own->gradient, own->rgb, &none, &why))
    {
        r = litryn_native_scene_effect_refused(t, at,
                                               why == LITRYN_SVG_BOUND
                                                   ? LITRYN_PUBLISHING_HINT_SVG_BOUND
                                                   : LITRYN_PUBLISHING_HINT_SVG_UNSUPPORTED);
        none = true;
    }
    own->unfilled = own->unfilled || none;
    return r;
}

/* A rectangle's outline from its corners (user units, Q31.32), appended to `kept`. */
static litryn_result svg_band(litryn_vector *kept, const int64_t corner[4][2])
{
    litryn_path_segment rect[5] = {{.verb = LITRYN_PATH_MOVE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_LINE},
                                   {.verb = LITRYN_PATH_CLOSE}};
    for (size_t c = 0; c < 4; ++c)
    {
        rect[c].x[0] = corner[c][0];
        rect[c].y[0] = corner[c][1];
    }
    return litryn_vector_append(kept, rect, 5);
}

/* A glyph's band of a decoration line (svg_decoration): its corners, user units, left top, right
 * top, right bottom, left bottom, from its pen position over its advance and the spacing after it
 * along its baseline (set through its own map), from `top` to `bottom` (user units, Q31.32, up
 * from the baseline) across it, along the image of its block axis. */
static litryn_result svg_band_corners(const svg_placed *g, int64_t top, int64_t bottom,
                                      int64_t corner[4][2])
{
    const int64_t bound = INT64_C(1) << 30;
    if (g->advance <= -bound || g->advance >= bound || g->offset <= -bound || g->offset >= bound)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool wide = g->widen[1] != 0;
    litryn_affine map;
    TRY(litryn_effect_glyph_map(g->size, g->upem, wide ? g->widen[0] : 1, wide ? g->widen[1] : 1,
                                g->turned ? g->axes : NULL, g->x, g->y, &map));
    int64_t ends[2][2];
    TRY(litryn_affine_apply(&map, -g->offset * (INT64_C(1) << 32), 0, &ends[0][0], &ends[0][1]));
    TRY(litryn_affine_apply(&map, (g->advance - g->offset) * (INT64_C(1) << 32), 0, &ends[1][0],
                            &ends[1][1]));
    /* The images of its inline and block axes (Q31.32; upright: x, and y down). */
    const double inline_x = g->turned ? (double)g->axes[0] / 4294967296.0 : 1;
    const double inline_y = g->turned ? (double)g->axes[1] / 4294967296.0 : 0;
    const double block_x = g->turned ? (double)g->axes[2] / 4294967296.0 : 0;
    const double block_y = g->turned ? (double)g->axes[3] / 4294967296.0 : 1;
    const double limit = 2305843009213693952.0; /* 2^61 */
    const double spacing = (double)g->spacing;
    const double across[4] = {(double)top, (double)top, (double)bottom, (double)bottom};
    for (size_t c = 0; c < 4; ++c)
    {
        const int64_t *end = ends[c == 1 || c == 2];
        const double along = c == 1 || c == 2 ? spacing : 0;
        const double x = (double)end[0] + along * inline_x - across[c] * block_x;
        const double y = (double)end[1] + along * inline_y - across[c] * block_y;
        if (!(x > -limit && x < limit && y > -limit && y < limit))
        {
            return LITRYN_ERROR_LIMIT;
        }
        corner[c][0] = (int64_t)x;
        corner[c][1] = (int64_t)y;
    }
    return LITRYN_OK;
}

/* A decoration band's frame (svg_decoration): its corners (svg_band_corners: left top, right
 * top, right bottom, left bottom) at `top` and `bottom` up from its baseline give its length
 * along it and the map from (u along from its start, v up from its baseline) to user units. */
typedef struct svg_band_frame
{
    double origin[2], along[2], up[2], length, bottom;
} svg_band_frame;

static bool svg_frame(const int64_t corner[4][2], int64_t top, int64_t bottom, svg_band_frame *f)
{
    const double dx = (double)(corner[1][0] - corner[0][0]);
    const double dy = (double)(corner[1][1] - corner[0][1]);
    f->length = sqrt(dx * dx + dy * dy);
    if (!(f->length > 0) || top <= bottom)
    {
        return false;
    }
    const double across = (double)(top - bottom);
    f->along[0] = dx / f->length;
    f->along[1] = dy / f->length;
    f->up[0] = (double)(corner[0][0] - corner[3][0]) / across;
    f->up[1] = (double)(corner[0][1] - corner[3][1]) / across;
    f->origin[0] = (double)corner[3][0];
    f->origin[1] = (double)corner[3][1];
    f->bottom = (double)bottom;
    return true;
}

/* A point of the frame, (u along, v up), in user units, Q31.32. */
static litryn_result svg_frame_point(const svg_band_frame *f, double u, double v, int64_t *x,
                                     int64_t *y)
{
    const double limit = 2305843009213693952.0; /* 2^61 */
    const double px = f->origin[0] + u * f->along[0] + (v - f->bottom) * f->up[0];
    const double py = f->origin[1] + u * f->along[1] + (v - f->bottom) * f->up[1];
    if (!(px > -limit && px < limit && py > -limit && py < limit))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *x = (int64_t)llround(px);
    *y = (int64_t)llround(py);
    return LITRYN_OK;
}

/* A closed polygon of the frame's points (u, v pairs), appended to `kept`. */
static litryn_result svg_frame_polygon(paint_stream *t, litryn_vector *kept,
                                       const svg_band_frame *f, const double (*point)[2],
                                       size_t count)
{
    TRY(charge(t->s, count));
    TRY(litryn_vector_reserve(kept, kept->length + count + 1));
    for (size_t i = 0; i < count; ++i)
    {
        litryn_path_segment segment = {.verb = i ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE};
        TRY(svg_frame_point(f, point[i][0], point[i][1], &segment.x[0], &segment.y[0]));
        TRY(litryn_vector_append(kept, &segment, 1));
    }
    const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
    return litryn_vector_append(kept, &close, 1);
}

/* A dot of the frame: a circle about (u, v) of radius `r`, four cubic quarters. */
static litryn_result svg_frame_dot(paint_stream *t, litryn_vector *kept, const svg_band_frame *f,
                                   double u, double v, double r)
{
    TRY(charge(t->s, 6));
    const double k = 0.5522847498307936 * r; /* A quarter circle's control distance. */
    const double at[4][2] = {{r, 0}, {0, r}, {-r, 0}, {0, -r}};
    litryn_path_segment segment[6] = {{.verb = LITRYN_PATH_MOVE}};
    TRY(svg_frame_point(f, u + r, v, &segment[0].x[0], &segment[0].y[0]));
    for (size_t q = 0; q < 4; ++q)
    {
        const double *a = at[q];
        const double *b = at[(q + 1) % 4];
        /* The tangent at a is a turned a quarter forwards, at b backwards. */
        const double c[3][2] = {{a[0] - k * a[1] / r, a[1] + k * a[0] / r},
                                {b[0] + k * b[1] / r, b[1] - k * b[0] / r},
                                {b[0], b[1]}};
        segment[q + 1].verb = LITRYN_PATH_CUBIC;
        for (size_t i = 0; i < 3; ++i)
        {
            TRY(svg_frame_point(f, u + c[i][0], v + c[i][1], &segment[q + 1].x[i],
                                &segment[q + 1].y[i]));
        }
    }
    segment[5].verb = LITRYN_PATH_CLOSE;
    return litryn_vector_append(kept, segment, 6);
}

/* The part of a dot of the frame (a circle about (u, v) of radius `r`) between `from` and `to`
 * along it: its arcs from the angle where u is `to` round to where it is `from`, above and below,
 * joined by the chords at either cut, each arc in cubic pieces of at most a quarter turn. */
static litryn_result svg_frame_dot_cut(paint_stream *t, litryn_vector *kept,
                                       const svg_band_frame *f, double u, double v, double r,
                                       double from, double to)
{
    const double pi = 3.14159265358979323846;
    const double hi = (to - u) / r;
    const double lo = (from - u) / r;
    /* The angles (from the u axis towards v) where the circle meets each cut. */
    const double right = hi >= 1 ? 0 : hi <= -1 ? pi : acos(hi);
    const double left = lo <= -1 ? pi : lo >= 1 ? 0 : acos(lo);
    if (!(right < left))
    {
        return LITRYN_OK;
    }
    const double arcs[2][2] = {{right, left}, {2 * pi - left, 2 * pi - right}};
    TRY(charge(t->s, 12));
    TRY(litryn_vector_reserve(kept, kept->length + 12));
    for (size_t a = 0; a < 2; ++a)
    {
        const double start = arcs[a][0];
        const double span = arcs[a][1] - arcs[a][0];
        const size_t pieces = span > pi / 2 ? 2 : 1; /* An arc is at most a half turn. */
        litryn_path_segment segment = {.verb = a ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE};
        TRY(svg_frame_point(f, u + r * cos(start), v + r * sin(start), &segment.x[0],
                            &segment.y[0]));
        TRY(litryn_vector_append(kept, &segment, 1));
        const double step = span / (double)pieces;
        const double k = 4.0 / 3.0 * tan(step / 4) * r;
        for (size_t q = 0; q < pieces; ++q)
        {
            const double a0 = start + step * (double)q;
            const double a1 = a0 + step;
            const double c[3][2] = {{r * cos(a0) - k * sin(a0), r * sin(a0) + k * cos(a0)},
                                    {r * cos(a1) + k * sin(a1), r * sin(a1) - k * cos(a1)},
                                    {r * cos(a1), r * sin(a1)}};
            segment = (litryn_path_segment){.verb = LITRYN_PATH_CUBIC};
            for (size_t i = 0; i < 3; ++i)
            {
                TRY(svg_frame_point(f, u + c[i][0], v + c[i][1], &segment.x[i], &segment.y[i]));
            }
            TRY(litryn_vector_append(kept, &segment, 1));
        }
    }
    const litryn_path_segment close = {.verb = LITRYN_PATH_CLOSE};
    return litryn_vector_append(kept, &close, 1);
}

/* The parts of a decoration line kept along its frame where it skips ink (svg_band_keep): spans
 * of u, ascending and apart, `span` NULL for the whole line uncut. */
typedef struct svg_keep
{
    const double (*span)[2];
    size_t count;
} svg_keep;

/* The heights of a styled line about its solid band [bottom, top] (t its thickness), up from the
 * baseline: a double line's two bands, the second a half thickness away from the text (below an
 * underline, above an overline; a line-through's pair centred where its line is); a wavy line's
 * reach, four thicknesses from the line's edge nearest the text (centred for a line-through).
 * After Firefox's forms (CSS Text Decoration 3 §2.3 leaves their form to the user agent). */
static void svg_line_reach(unsigned line, double top, double bottom, double double_band[2][2],
                           double wave[2])
{
    const double th = top - bottom;
    const double centre = (top + bottom) / 2;
    if (line == LITRYN_SVG_UNDERLINE)
    {
        double_band[0][0] = top;
        double_band[0][1] = bottom;
        double_band[1][0] = bottom - th / 2;
        double_band[1][1] = bottom - 1.5 * th;
        wave[0] = top;
        wave[1] = top - 4 * th;
    }
    else if (line == LITRYN_SVG_OVERLINE)
    {
        double_band[0][0] = top + 1.5 * th;
        double_band[0][1] = top + th / 2;
        double_band[1][0] = top;
        double_band[1][1] = bottom;
        wave[0] = bottom + 4 * th;
        wave[1] = bottom;
    }
    else
    {
        double_band[0][0] = centre + 1.25 * th;
        double_band[0][1] = centre + 0.25 * th;
        double_band[1][0] = centre - 0.25 * th;
        double_band[1][1] = centre - 1.25 * th;
        wave[0] = centre + 2 * th;
        wave[1] = centre - 2 * th;
    }
}

/* A polyline offset by `h` to its left (up, in the frame), mitred: out has `count` points. */
static void svg_offset(const double (*c)[2], size_t count, double h, double (*out)[2])
{
    for (size_t i = 0; i < count; ++i)
    {
        double n[2][2] = {{0, 0}, {0, 0}};
        for (size_t s = 0; s < 2; ++s)
        {
            const size_t a = s ? i : i - 1;
            if ((!s && i == 0) || (s && i + 1 == count))
            {
                continue;
            }
            const double dx = c[a + 1][0] - c[a][0];
            const double dy = c[a + 1][1] - c[a][1];
            const double length = sqrt(dx * dx + dy * dy);
            n[s][0] = -dy / length;
            n[s][1] = dx / length;
        }
        if (i == 0)
        {
            n[0][0] = n[1][0];
            n[0][1] = n[1][1];
        }
        if (i + 1 == count)
        {
            n[1][0] = n[0][0];
            n[1][1] = n[0][1];
        }
        const double dot = 1 + n[0][0] * n[1][0] + n[0][1] * n[1][1];
        out[i][0] = c[i][0] + h * (n[0][0] + n[1][0]) / dot;
        out[i][1] = c[i][1] + h * (n[0][1] + n[1][1]) / dot;
    }
}

/* The points of a u-increasing polyline within [from, to], cut at both ends; their count. */
static size_t svg_clip_polyline(const double (*p)[2], size_t count, double from, double to,
                                double (*out)[2])
{
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const double *b = p[i];
        if (i)
        {
            const double *a = p[i - 1];
            for (size_t end = 0; end < 2; ++end)
            {
                const double cut = end ? to : from;
                if (a[0] < cut && b[0] > cut)
                {
                    out[n][0] = cut;
                    out[n][1] = a[1] + (cut - a[0]) / (b[0] - a[0]) * (b[1] - a[1]);
                    ++n;
                }
            }
        }
        if (b[0] >= from && b[0] <= to)
        {
            out[n][0] = b[0];
            out[n][1] = b[1];
            ++n;
        }
    }
    return n;
}

/* A styled line (dotted, dashed, wavy; svg_line_reach) of its frame, from its start over its
 * length, its pattern starting at the frame's start, cut at its end: dots of the line's
 * thickness about its centre, the first at the start, two thicknesses apart; dashes three
 * thicknesses long, three apart; a wave whose centre runs down at 45 degrees from its top at the
 * start across three thicknesses, flat two along its bottom, up across three and flat two along
 * its top, ten thicknesses a period, stroked the line's thickness wide with mitred corners. After
 * Firefox's forms, in whole multiples of the thickness where Firefox's own measure a little less
 * (CSS Text Decoration 3 §2.3 leaves their form to the user agent). */
static litryn_result svg_line_pattern(paint_stream *t, litryn_vector *kept, const svg_band_frame *f,
                                      unsigned style, unsigned line, double top, double bottom,
                                      const svg_keep *keep)
{
    const double th = top - bottom;
    const double centre = (top + bottom) / 2;
    const double length = f->length;
    const double whole[1][2] = {{0, length}};
    const double (*span)[2] = keep->span ? keep->span : whole;
    const size_t spans = keep->span ? keep->count : 1;
    if (style == LITRYN_SVG_DOTTED)
    {
        const double r = th / 2;
        double u = 0;
        while (u <= length)
        {
            /* Whole inside a kept span, else its parts in each it meets. */
            for (size_t k = 0; k < spans; ++k)
            {
                if (u + r <= span[k][0] || u - r >= span[k][1])
                {
                    continue;
                }
                TRY(!keep->span || (u - r >= span[k][0] && u + r <= span[k][1])
                        ? svg_frame_dot(t, kept, f, u, centre, r)
                        : svg_frame_dot_cut(t, kept, f, u, centre, r, span[k][0], span[k][1]));
            }
            u += 2 * th;
        }
        return LITRYN_OK;
    }
    if (style == LITRYN_SVG_DASHED)
    {
        double u = 0;
        while (u < length)
        {
            const double end = u + 3 * th < length ? u + 3 * th : length;
            for (size_t k = 0; k < spans; ++k)
            {
                const double from = u > span[k][0] ? u : span[k][0];
                const double to = end < span[k][1] ? end : span[k][1];
                if (from < to)
                {
                    const double box[4][2] = {{from, top}, {to, top}, {to, bottom}, {from, bottom}};
                    TRY(svg_frame_polygon(t, kept, f, box, 4));
                }
            }
            u += 6 * th;
        }
        return LITRYN_OK;
    }
    double band[2][2];
    double wave[2];
    svg_line_reach(line, top, bottom, band, wave);
    const double high = wave[0] - th / 2;
    const double low = wave[1] + th / 2;
    const double period = 10 * th;
    /* The centre line from a period before the start to one after the end. */
    const double periods = ceil(length / period) + 2;
    if (!(periods < 1e9))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t count = (size_t)periods * 4 + 1;
    /* The centre line, its two offsets, the shape (both offsets cut, two points more each) and
     * the lower offset cut. */
    if (count > (SIZE_MAX / sizeof(double[2]) - 6) / 6)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t room = 6 * count + 6;
    double (*c)[2] = NULL;
    TRY(litryn_allocate(t->s->allocator, room * sizeof(*c), _Alignof(double), (void **)&c));
    double (*upper)[2] = c + count;
    double (*lower)[2] = c + 2 * count;
    double (*shape)[2] = c + 3 * count;
    double (*cut)[2] = c + 5 * count + 4;
    static const double step[4][2] = {{-2, 0}, {0, 0}, {3, 1}, {5, 1}};
    for (size_t i = 0; i < count; ++i)
    {
        const double base = -period + period * (double)(i / 4);
        c[i][0] = base + step[i % 4][0] * th;
        c[i][1] = step[i % 4][1] != 0 ? low : high;
    }
    svg_offset((const double (*)[2])c, count, th / 2, upper);
    svg_offset((const double (*)[2])c, count, -th / 2, lower);
    /* One outline for each kept span: its upper offset cut there, and its lower one back. */
    litryn_result r = LITRYN_OK;
    for (size_t k = 0; r == LITRYN_OK && k < spans; ++k)
    {
        const double from = span[k][0] > 0 ? span[k][0] : 0;
        const double to = span[k][1] < length ? span[k][1] : length;
        size_t n = svg_clip_polyline((const double (*)[2])upper, count, from, to, shape);
        const size_t m = svg_clip_polyline((const double (*)[2])lower, count, from, to, cut);
        for (size_t i = 0; i < m; ++i)
        {
            shape[n + i][0] = cut[m - 1 - i][0];
            shape[n + i][1] = cut[m - 1 - i][1];
        }
        n += m;
        r = n >= 3 && from < to ? svg_frame_polygon(t, kept, f, (const double (*)[2])shape, n)
                                : LITRYN_OK;
    }
    litryn_deallocate(t->s->allocator, c, room * sizeof(*c), _Alignof(double));
    return r;
}

/* One band of decoration line `line` (corners at `top`, `bottom`) in its style: solid as its
 * corners, double as two bands, the others as svg_line_pattern draws them; where it skips ink,
 * only its parts in `keep`'s spans. */
static litryn_result svg_band_styled(paint_stream *t, litryn_vector *kept, const int64_t c[4][2],
                                     unsigned style, unsigned line, int64_t top, int64_t bottom,
                                     const svg_keep *keep)
{
    const bool solid = style == LITRYN_SVG_SOLID ||
                       (style == LITRYN_SVG_DOUBLE && line != LITRYN_SVG_LINE_THROUGH);
    if (solid && !keep->span)
    {
        TRY(svg_band(kept, c));
    }
    svg_band_frame f;
    if ((style == LITRYN_SVG_SOLID && !keep->span) || !svg_frame(c, top, bottom, &f))
    {
        return LITRYN_OK;
    }
    if (style != LITRYN_SVG_SOLID && style != LITRYN_SVG_DOUBLE)
    {
        return svg_line_pattern(t, kept, &f, style, line, (double)top, (double)bottom, keep);
    }
    const double whole[1][2] = {{0, f.length}};
    const double (*span)[2] = keep->span ? keep->span : whole;
    const size_t spans = keep->span ? keep->count : 1;
    double band[2][2];
    double wave[2];
    svg_line_reach(line, (double)top, (double)bottom, band, wave);
    if (style == LITRYN_SVG_SOLID)
    {
        band[0][0] = band[1][0] = (double)top;
        band[0][1] = band[1][1] = (double)bottom;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        /* The solid band itself is drawn above, from its corners, when it is whole. */
        const bool own = band[k][0] == (double)top && band[k][1] == (double)bottom;
        if ((own && (!solid || !keep->span)) || (style == LITRYN_SVG_SOLID && k))
        {
            continue;
        }
        for (size_t s = 0; s < spans; ++s)
        {
            const double box[4][2] = {{span[s][0], band[k][0]},
                                      {span[s][1], band[k][0]},
                                      {span[s][1], band[k][1]},
                                      {span[s][0], band[k][1]}};
            TRY(svg_frame_polygon(t, kept, &f, box, 4));
        }
    }
    return LITRYN_OK;
}

/* The band of decoration line `line` of `it`, up from a baseline (user units, Q31.32): its
 * decorating element's face's line (`face`, `upem`, one of its glyphs' faces) at its font size,
 * as the text writers draw a text line's (litryn_font_opentype_face_lines: an underline down
 * from the face's underline position, a line-through down from its strikeout position, an
 * overline up from its ascender, each its thickness: OpenType's post and OS/2 give the top of
 * each line). */
static litryn_result svg_band_line(paint_stream *t, const litryn_svg_item *it, litryn_u64 face,
                                   litryn_u32 upem, unsigned line, int64_t *top, int64_t *bottom)
{
    int64_t m[5];
    TRY(charge(t->s, 1));
    TRY(litryn_font_opentype_face_lines(t->s->fonts, (litryn_typesetting_face){.value = face}, m));
    const int64_t bound = INT64_C(1) << 30;
    for (size_t c = 0; c < 5; ++c)
    {
        if (m[c] <= -bound || m[c] >= bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    const int64_t high = line == LITRYN_SVG_UNDERLINE  ? m[0]
                         : line == LITRYN_SVG_OVERLINE ? m[4] + m[1]
                                                       : m[2];
    const int64_t low = line == LITRYN_SVG_UNDERLINE  ? high - m[1]
                        : line == LITRYN_SVG_OVERLINE ? m[4]
                                                      : m[2] - m[3];
    TRY(litryn_layout_scale_design(high, it->size, upem, top));
    return litryn_layout_scale_design(low, it->size, upem, bottom);
}

/* Where decoration line `line` of `it` skips ink (text-decoration-skip-ink, CSS Text
 * Decoration 4 §2.6): an underline or overline, not under `none`, is interrupted across each
 * glyph it runs across (`members`, indices of `layout`'s glyphs; under `auto` not one of a Han,
 * Hiragana, Katakana, Bopomofo or Hangul run) from the least to the greatest u where the
 * glyph's outline meets the line's reach across (its band; a double line's two; a wave's
 * depth), widened by the line's thickness on either side, as Firefox 161 skips (Chrome 158
 * caps the widening at 13 CSS pixels). Into `spans` the kept parts of [0, the band's length]
 * along its frame (corners `c`), and *keep those, or the whole uncut where no glyph meets it.
 * The outlines are the glyphs' own, set where they stand (unbent: a bent band is cut before
 * it is bent, in its line's space), so the cut is the glyphs' exactly. */
static litryn_result svg_band_keep(paint_stream *t, const litryn_svg_item *it,
                                   const svg_layout *layout, const litryn_vector *members,
                                   const int64_t c[4][2], unsigned line, int64_t top,
                                   int64_t bottom, litryn_vector *outline, litryn_vector *ink,
                                   litryn_vector *spans, svg_keep *keep)
{
    *keep = (svg_keep){0};
    svg_band_frame f;
    if (it->skip_ink == LITRYN_SVG_SKIP_NONE || line == LITRYN_SVG_LINE_THROUGH ||
        !svg_frame(c, top, bottom, &f))
    {
        return LITRYN_OK;
    }
    const double th = (double)(top - bottom);
    double band[2][2];
    double wave[2];
    double low = (double)bottom;
    double high = (double)top;
    svg_line_reach(line, (double)top, (double)bottom, band, wave);
    if (it->decoration_style == LITRYN_SVG_DOUBLE)
    {
        high = band[0][0];
        low = band[1][1];
    }
    else if (it->decoration_style == LITRYN_SVG_WAVY)
    {
        high = wave[0];
        low = wave[1];
    }
    const double det = f.along[0] * f.up[1] - f.along[1] * f.up[0];
    const double widen = th * sqrt(f.up[0] * f.up[0] + f.up[1] * f.up[1]);
    if (!(det != 0) || !(widen > 0))
    {
        return LITRYN_OK;
    }
    const svg_placed *placed = layout->placed.data;
    const size_t *member = members->data;
    spans->length = 0;
    /* The gaps first, each at its place among those before (nearly in order already). */
    for (size_t m = 0; m < members->length; ++m)
    {
        const svg_placed *g = &placed[member[m]];
        if (g->cjk && it->skip_ink == LITRYN_SVG_SKIP_AUTO)
        {
            continue;
        }
        ink->length = 0;
        TRY(svg_glyph(t, g->face, g->glyph, g->size, g->upem, g->widen, g->turned ? g->axes : NULL,
                      g->x, g->y, outline, ink));
        static const size_t degree[] = {0, 1, 2, 3, 0};
        const litryn_path_segment *q = ink->data;
        double least = INFINITY;
        double most = -INFINITY;
        double pen[2] = {0, 0};
        double start[2] = {0, 0};
        TRY(charge(t->s, ink->length));
        for (size_t k = 0; k < ink->length; ++k)
        {
            double p[4][2];
            p[0][0] = pen[0];
            p[0][1] = pen[1];
            const size_t d = (unsigned)q[k].verb <= LITRYN_PATH_CLOSE ? degree[q[k].verb] : 0;
            const size_t points = q[k].verb == LITRYN_PATH_MOVE ? 1 : d;
            for (size_t i = 0; i < points; ++i)
            {
                /* (u, v) of the point: its offset from the frame's origin in along and up. */
                const double x = (double)q[k].x[i] - f.origin[0];
                const double y = (double)q[k].y[i] - f.origin[1];
                p[q[k].verb == LITRYN_PATH_MOVE ? 0 : i + 1][0] = (x * f.up[1] - y * f.up[0]) / det;
                p[q[k].verb == LITRYN_PATH_MOVE ? 0 : i + 1][1] =
                    f.bottom + (f.along[0] * y - f.along[1] * x) / det;
            }
            if (q[k].verb == LITRYN_PATH_MOVE)
            {
                memcpy(start, p[0], sizeof(start));
                memcpy(pen, p[0], sizeof(pen));
                continue;
            }
            if (q[k].verb == LITRYN_PATH_CLOSE)
            {
                p[1][0] = start[0];
                p[1][1] = start[1];
                litryn_text_svg_band_reach((const double (*)[2])p, 1, low, high, &least, &most);
                memcpy(pen, start, sizeof(pen));
                continue;
            }
            litryn_text_svg_band_reach((const double (*)[2])p, d, low, high, &least, &most);
            memcpy(pen, p[d], sizeof(pen));
        }
        if (!(least <= most))
        {
            continue;
        }
        const double gap[2] = {least - widen, most + widen};
        TRY(litryn_vector_append(spans, gap, 1));
        double (*all)[2] = spans->data;
        for (size_t k = spans->length - 1; k > 0 && all[k - 1][0] > all[k][0]; --k)
        {
            const double swap[2] = {all[k][0], all[k][1]};
            memcpy(all[k], all[k - 1], sizeof(swap));
            memcpy(all[k - 1], swap, sizeof(swap));
        }
    }
    /* The gaps, in order, turned in place into what lies between them within the band (one
     * more than there are gaps at most). */
    TRY(litryn_vector_reserve(spans, spans->length + 1));
    double (*all)[2] = spans->data;
    size_t kept = 0;
    double from = 0;
    bool cut = false;
    for (size_t k = 0; k <= spans->length; ++k)
    {
        const double to = k < spans->length ? all[k][0] : f.length;
        const double next = k < spans->length ? all[k][1] : f.length;
        if (k < spans->length && (all[k][1] <= 0 || all[k][0] >= f.length))
        {
            continue; /* Beyond the band. */
        }
        cut |= k < spans->length;
        if ((to < f.length ? to : f.length) > from)
        {
            all[kept][0] = from;
            all[kept][1] = to < f.length ? to : f.length;
            ++kept;
        }
        from = next > from ? next : from;
    }
    spans->length = kept;
    *keep =
        cut ? (svg_keep){.span = (const double (*)[2])spans->data, .count = kept} : (svg_keep){0};
    return LITRYN_OK;
}

/* A decoration's band (svg_band_styled) into `kept`: as it stands, or, for one of glyphs bent
 * along a path (`bent`, its first glyph), drawn on their line unbent and bent onto that path as
 * they are (svg_bend), `state` the path last read and `flat` room for the unbent band. */
static litryn_result svg_band_drawn(paint_stream *t, const litryn_svg_drawing *d,
                                    const svg_layout *layout, svg_path_state *state,
                                    const svg_placed *bent, litryn_vector *kept,
                                    litryn_vector *flat, const int64_t c[4][2], unsigned style,
                                    unsigned line, int64_t top, int64_t bottom,
                                    const svg_keep *keep)
{
    if (!bent)
    {
        return svg_band_styled(t, kept, c, style, line, top, bottom, keep);
    }
    if (state->path != bent->path)
    {
        bool refused = false;
        TRY(svg_path_read(t, d, bent->path, layout->scale, state, &refused));
        /* Read before, as its glyphs were bent along it. */
        REQUIRE(!refused);
    }
    flat->length = 0;
    TRY(svg_band_styled(t, flat, c, style, line, top, bottom, keep));
    TRY(charge(t->s, 1));
    return svg_bend(state, &d->paths[bent->path - 1], layout->scale, bent->bend_left, flat->data,
                    flat->length, kept);
}

/* The decoration `it` (litryn_svg_item.decoration, CSS Text Decoration 3 §2) of a laid-out text:
 * each line a band of its decorating element's face at its size (svg_band_line), one position and
 * thickness across each glyph of the runs it decorates, on that glyph's baseline
 * (svg_band_corners). Along one baseline the bands of glyphs set upright in
 * order join into one, across any gap (`dx`, `x`, textLength's steps); a glyph turned (`rotate`,
 * a path) takes its own. Glyphs bent along a path (`method="stretch"`) join likewise on their
 * line unbent, on one path from one place on it (a closed path's wrap parts them), and their band
 * is bent onto the path as their outlines are (svg_bend): one ribbon along it, its pattern
 * following it. Painted as a run is, in its element's paint. */
static litryn_result svg_decoration(paint_stream *t, const litryn_svg_drawing *d,
                                    const litryn_svg_item *it, const svg_layout *layout,
                                    size_t source, bool k100, litryn_authored_origin at)
{
    const svg_placed *p = layout->placed.data;
    litryn_vector kept;
    TRY(litryn_vector_init(&kept, t->s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_vector flat;
    litryn_result r = litryn_vector_init(&flat, t->s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    svg_path_state state = {0};
    r = r == LITRYN_OK ? litryn_vector_init(&state.chords, t->s->allocator,
                                            sizeof(litryn_path_chord), _Alignof(litryn_path_chord))
                       : r;
    /* The glyphs of the band being joined, and room to skip their ink (svg_band_keep). */
    litryn_vector members = {0};
    litryn_vector outline = {0};
    litryn_vector ink = {0};
    litryn_vector spans = {0};
    r = r == LITRYN_OK
            ? litryn_vector_init(&members, t->s->allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_init(&outline, t->s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&ink, t->s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&spans, t->s->allocator, sizeof(double[2]), _Alignof(double))
            : r;
    svg_keep keep = {0};
    /* The decorating element's face: that of its first glyph set in its own family, weight and
     * style, else of its first glyph (one position and thickness across it, CSS Text Decoration 3
     * §2.4, as Firefox draws them). */
    const svg_placed *own_face = NULL;
    const svg_placed *any_face = NULL;
    for (size_t k = 0; k < layout->placed.length && !own_face; ++k)
    {
        const svg_placed *g = &p[k];
        if (g->item < it->decorated[0] || g->item >= it->decorated[1])
        {
            continue;
        }
        const litryn_svg_item *run = &d->items[g->item];
        any_face = any_face ? any_face : g;
        own_face = run->family_length == it->family_length && run->weight == it->weight &&
                           run->italic == it->italic &&
                           !memcmp(d->text + run->family_first, d->text + it->family_first,
                                   it->family_length)
                       ? g
                       : NULL;
    }
    own_face = own_face ? own_face : any_face;
    for (unsigned line = 1; own_face && r == LITRYN_OK && line <= 4; line <<= 1)
    {
        int64_t top = 0;
        int64_t bottom = 0;
        r = it->decoration & line
                ? svg_band_line(t, it, own_face->face, own_face->upem, line, &top, &bottom)
                : LITRYN_OK;
        if (r == LITRYN_OK && it->thick)
        {
            /* text-decoration-thickness: the face's line's edge nearest the text kept, so an
             * underline grows down from its top and an overline up from the ascender; a
             * line-through keeps its centre (as Firefox 161 draws them). */
            const int64_t centre = bottom + (top - bottom) / 2;
            top = line == LITRYN_SVG_UNDERLINE  ? top
                  : line == LITRYN_SVG_OVERLINE ? bottom + it->thickness
                                                : centre + it->thickness / 2;
            bottom = top - it->thickness;
        }
        if (r == LITRYN_OK && top <= bottom)
        {
            continue; /* No thickness: no line. */
        }
        /* The band being joined, upright, whether one is open, and the bent glyph it starts at
         * (its path and its place on it), if bent. */
        int64_t band[4][2] = {{0}};
        bool open = false;
        const svg_placed *bent = NULL;
        for (size_t k = 0; r == LITRYN_OK && (it->decoration & line) && k <= layout->placed.length;
             ++k)
        {
            const svg_placed *g = k < layout->placed.length ? &p[k] : NULL;
            if (g && (g->item < it->decorated[0] || g->item >= it->decorated[1] || g->hidden ||
                      (!g->advance && !g->spacing)))
            {
                continue;
            }
            int64_t corner[4][2];
            r = g ? svg_band_corners(g, top, bottom, corner) : LITRYN_OK;
            const bool along = g && g->bent_count && bent && g->path == bent->path &&
                               g->bend_left == bent->bend_left;
            if (r == LITRYN_OK && g && open && !g->turned && corner[0][1] == band[0][1] &&
                corner[3][1] == band[3][1] && corner[0][0] >= band[0][0] &&
                (g->bent_count ? along : !bent))
            {
                /* Joined: upright on the open band's baseline, at or after its start, bent along
                 * the same path from the same place, or unbent. */
                band[1][0] = band[2][0] = corner[1][0] > band[1][0] ? corner[1][0] : band[1][0];
                r = litryn_vector_append(&members, &k, 1);
                continue;
            }
            r = r == LITRYN_OK && open
                    ? svg_band_keep(t, it, layout, &members, (const int64_t (*)[2])band, line, top,
                                    bottom, &outline, &ink, &spans, &keep)
                    : r;
            r = r == LITRYN_OK && open
                    ? svg_band_drawn(t, d, layout, &state, bent, &kept, &flat,
                                     (const int64_t (*)[2])band, it->decoration_style, line, top,
                                     bottom, &keep)
                    : r;
            open = false;
            bent = NULL;
            members.length = 0;
            r = r == LITRYN_OK && g ? litryn_vector_append(&members, &k, 1) : r;
            if (r == LITRYN_OK && g && g->turned)
            {
                r = svg_band_keep(t, it, layout, &members, (const int64_t (*)[2])corner, line, top,
                                  bottom, &outline, &ink, &spans, &keep);
                r = r == LITRYN_OK ? svg_band_drawn(t, d, layout, &state, g->bent_count ? g : NULL,
                                                    &kept, &flat, (const int64_t (*)[2])corner,
                                                    it->decoration_style, line, top, bottom, &keep)
                                   : r;
                members.length = 0;
            }
            else if (r == LITRYN_OK && g)
            {
                memcpy(band, corner, sizeof(band));
                open = true;
                bent = g->bent_count ? g : NULL;
            }
        }
    }
    litryn_svg_item own = *it;
    r = r == LITRYN_OK ? svg_box_paint(t, d, layout, &own, at) : r;
    r = r == LITRYN_OK ? svg_record(t, d, &own, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&flat);
    litryn_vector_destroy(&state.chords);
    litryn_vector_destroy(&members);
    litryn_vector_destroy(&outline);
    litryn_vector_destroy(&ink);
    litryn_vector_destroy(&spans);
    return r;
}

static litryn_result svg_placed_run(paint_stream *t, const litryn_svg_drawing *d,
                                    const litryn_svg_item *it, size_t k, const svg_layout *layout,
                                    size_t *next, size_t source, bool k100,
                                    litryn_authored_origin at)
{
    litryn_native_scene *s = t->s;
    const litryn_vector *placed = &layout->placed;
    const svg_placed *p = placed->data;
    litryn_vector kept;
    litryn_vector outline;
    TRY(litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    litryn_result r = litryn_vector_init(&outline, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    for (; r == LITRYN_OK && *next < placed->length && p[*next].item == k; ++*next)
    {
        const svg_placed *g = &p[*next];
        if (it->unpainted || g->hidden)
        {
            continue;
        }
        if (g->bent_count)
        {
            REQUIRE(g->bent_first <= layout->bent.length &&
                    g->bent_count <= layout->bent.length - g->bent_first);
            r = charge(s, 1);
            r = r == LITRYN_OK
                    ? litryn_vector_append(
                          &kept, (const litryn_path_segment *)layout->bent.data + g->bent_first,
                          g->bent_count)
                    : r;
            continue;
        }
        r = svg_glyph(t, g->face, g->glyph, g->size, g->upem, g->widen, g->turned ? g->axes : NULL,
                      g->x, g->y, &outline, &kept);
    }
    litryn_svg_item own = *it;
    r = r == LITRYN_OK && !it->unpainted ? svg_box_paint(t, d, layout, &own, at) : r;
    r = r == LITRYN_OK && !it->unpainted ? svg_record(t, d, &own, &kept, source, k100) : r;
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&outline);
    return r;
}

/* A placed SVG as native paint (above); in a document with a CMYK profile, its fills and strokes
 * in exactly #000 (an unset fill among them) print as K100. */
static litryn_result paint_drawing_items(paint_stream *t, const litryn_svg_drawing *d,
                                         const litryn_layout_unit clip[4],
                                         const litryn_layout_unit image[4], size_t source,
                                         litryn_authored_origin at, svg_layout *layout)
{
    size_t placed_next = 0; /* A positioned text's next glyph (svg_text). */
    size_t laid = SIZE_MAX; /* The first run of the text laid out last. */
    /* A decoration's box gradient asks every text's box (svg_text_box). */
    layout->want_box = false;
    for (size_t k = 0; k < d->item_count; ++k)
    {
        layout->want_box |=
            d->items[k].kind == LITRYN_SVG_TEXT_DECORATION && d->items[k].box_gradient;
    }
    REQUIRE(d && clip[2] > clip[0] && clip[3] > clip[1] && image[2] > image[0] &&
            image[3] > image[1]);
    /* The window, in page units, kept for the scene's life. */
    litryn_path_segment *kept = NULL;
    TRY(window_rectangle(t->s, &kept));
    TRY(litryn_path_rectangle_segments(clip[0], clip[1], clip[2], clip[3], kept));
    const litryn_text_svg_scope outer = {.matrix = litryn_affine_identity(),
                                         .opacity = LITRYN_AFFINE_ONE,
                                         .clipped = true,
                                         .clip = kept,
                                         .clip_count = 5};
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &outer));
    /* User units onto the page: the viewport's unit square onto the image's rectangle. */
    litryn_text_svg_scope inner = {.opacity = LITRYN_AFFINE_ONE};
    TRY(litryn_svg_placement(d, image, &inner.matrix));
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &inner));
    /* Each scope's map from its user units onto the page (a textPath's scale, svg_scale); a map
     * past Q31.32 keeps its parent's. */
    layout->maps.length = 0;
    TRY(litryn_vector_append(&layout->maps, &inner.matrix, 1));
    const bool k100 = t->model->cmyk_profile[0] != 0;
    for (size_t k = 0; k < d->item_count; ++k)
    {
        TRY(charge(t->s, 1));
        const litryn_svg_item *it = &d->items[k];
        if (it->kind == LITRYN_SVG_OPEN)
        {
            const litryn_text_svg_scope scope = {
                .matrix = it->matrix,
                .opacity = it->opacity,
                .clipped = it->clip_count != 0,
                .clip = it->clip_count ? d->segments + it->clip_first : NULL,
                .clip_count = it->clip_count,
                .clip_even_odd = it->clip_even_odd};
            TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
            const litryn_affine *outer_map =
                (const litryn_affine *)layout->maps.data + layout->maps.length - 1;
            litryn_affine map = *outer_map;
            (void)litryn_affine_multiply(outer_map, &it->matrix, &map);
            TRY(litryn_vector_append(&layout->maps, &map, 1));
            continue;
        }
        if (it->kind == LITRYN_SVG_CLOSE)
        {
            TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
            REQUIRE(layout->maps.length > 1);
            --layout->maps.length;
            continue;
        }
        if (it->kind == LITRYN_SVG_TEXT_DECORATION ||
            (it->kind == LITRYN_SVG_TEXT_RUN && it->place_count))
        {
            /* The text's layout: at its first run, or at its decoration drawn before that run. */
            size_t start = k;
            if (it->kind == LITRYN_SVG_TEXT_DECORATION)
            {
                REQUIRE(it->decorated[0] <= it->decorated[1] && it->decorated[1] <= d->item_count);
                start = SIZE_MAX;
                for (size_t q = it->decorated[0]; start == SIZE_MAX && q < it->decorated[1]; ++q)
                {
                    start = d->items[q].kind == LITRYN_SVG_TEXT_RUN && d->items[q].place_count
                                ? q
                                : SIZE_MAX;
                }
            }
            if (start != SIZE_MAX && start >= k && d->items[start].start && laid != start)
            {
                if (!t->s->fonts)
                {
                    TRY(litryn_native_scene_effect_refused(t, at, LITRYN_PUBLISHING_HINT_SVG_TEXT));
                    continue;
                }
                bool refused = false;
                placed_next = 0;
                laid = start;
                const litryn_affine *map =
                    (const litryn_affine *)layout->maps.data + layout->maps.length - 1;
                TRY(svg_text(t, d, start, layout, svg_scale(map), at, &refused));
            }
            if (it->kind == LITRYN_SVG_TEXT_DECORATION)
            {
                TRY(start == SIZE_MAX || !t->s->fonts
                        ? LITRYN_OK
                        : svg_decoration(t, d, it, layout, source, k100, at));
                continue;
            }
            TRY(svg_placed_run(t, d, it, k, layout, &placed_next, source, k100, at));
            continue;
        }
        if (it->kind == LITRYN_SVG_TEXT_RUN)
        {
            TRY(svg_run(t, d, it, source, k100, at));
            continue;
        }
        litryn_text_svg_graphic paint = {.source = source,
                                         .page = t->page,
                                         .before_line = t->before,
                                         .path = d->segments + it->first,
                                         .path_count = it->count};
        litryn_layout_unit extent[4];
        REQUIRE(litryn_path_bounds(paint.path, paint.path_count, extent));
        paint.right = extent[2];
        paint.bottom = extent[3];
        for (size_t c = 0; c < 3; ++c)
        {
            paint.rgb[c] = it->rgb[c];
        }
        if (k100 && !it->gradient.count && !it->rgb[0] && !it->rgb[1] && !it->rgb[2])
        {
            /* Exactly black in a document with a CMYK profile prints as the page's black, K100,
             * so lines and outlined labels are not four-colour black; its preview is the same. */
            paint.ink = (litryn_ink){.space = LITRYN_INK_CMYK, .value = {0, 0, 0, LITRYN_INK_ONE}};
        }
        if (it->kind == LITRYN_SVG_STROKE)
        {
            paint.outlined = true;
            paint.stroke = it->width;
            paint.cap = it->cap;
            paint.join = it->join;
            paint.miter = it->miter;
            TRY(litryn_native_scene_hold_dash(
                t->s, it->dash_count ? d->dashes + it->dash_first : NULL, it->dash_count, &paint));
        }
        else
        {
            paint.even_odd = it->even_odd;
            TRY(svg_gradient(t->s, d, &it->gradient, &paint.gradient));
        }
        TRY(litryn_native_scene_stream_add(t, &paint));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

litryn_result litryn_native_scene_paint_drawing(paint_stream *t, const litryn_svg_drawing *d,
                                                const litryn_layout_unit clip[4],
                                                const litryn_layout_unit image[4], size_t source,
                                                litryn_authored_origin at)
{
    svg_layout layout = {0};
    litryn_allocator a = t->s->allocator;
    litryn_result r =
        litryn_vector_init(&layout.placed, a, sizeof(svg_placed), _Alignof(svg_placed));
    r = r == LITRYN_OK ? litryn_vector_init(&layout.bent, a, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&layout.maps, a, sizeof(litryn_affine), _Alignof(litryn_affine))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&layout.chunks, a, sizeof(svg_chunk), _Alignof(svg_chunk))
            : r;
    r = r == LITRYN_OK ? paint_drawing_items(t, d, clip, image, source, at, &layout) : r;
    litryn_vector_destroy(&layout.chunks);
    litryn_vector_destroy(&layout.maps);
    litryn_vector_destroy(&layout.bent);
    litryn_vector_destroy(&layout.placed);
    return r;
}
#endif

/* A placed SVG's gradient fill, its geometry in user units as a shape's (paint_drawing_items),
 * its stops, of `d`'s, held for the scene's life as hold_stops holds them. */
static litryn_result svg_gradient(litryn_native_scene *s, const litryn_svg_drawing *d,
                                  const litryn_svg_gradient *g, litryn_text_svg_gradient *out)
{
    *out = (litryn_text_svg_gradient){
        .radial = g->radial, .placed = g->count != 0, .angle_denominator = 1};
    memcpy(out->geometry, g->geometry, sizeof(g->geometry));
    if (!g->count)
    {
        return LITRYN_OK;
    }
    REQUIRE(g->first <= d->stop_count && g->count <= d->stop_count - g->first);
    litryn_vector held;
    TRY(litryn_vector_init(&held, s->allocator, sizeof(litryn_gradient_stop),
                           _Alignof(litryn_gradient_stop)));
    litryn_result r = litryn_vector_reserve_exact(&held, g->count);
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->held, s->held.length + 1) : r;
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&held);
        return r;
    }
    for (size_t c = 0; c < g->count; ++c)
    {
        const litryn_svg_stop *stop = &d->stops[g->first + c];
        const litryn_gradient_stop held_stop = {
            .rgb = (litryn_u32)stop->rgb[0] << 16 | (litryn_u32)stop->rgb[1] << 8 | stop->rgb[2],
            .at = {.numerator = stop->at_numerator, .denominator = stop->at_denominator}};
        (void)litryn_vector_append(&held, &held_stop, 1); /* Reserved. */
    }
    out->stops = held.data;
    out->count = g->count;
    return litryn_vector_append(&s->held, &held, 1); /* Reserved: it owns the stops now. */
}
