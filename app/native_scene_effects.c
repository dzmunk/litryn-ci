/* Shaded groups' effects: their content as the raster reads it, vector copies, pixels, the
 * cache. */
#include "effect_raster.h"
#include "glyph_geometry.h"
#include "hash_slot.h"
#include "integer_ratio.h"
#include "native_scene_internal.h"
#include "png_header.h"
#include "resource_digest.h"
#include <string.h>

static litryn_authored_origin shade_at(const litryn_publishing_effect *e);

/* A stroke as the raster reads it (effect_raster.h): its line, its outline (a line's two ends, made
 * in `boxes`), and an aligned one twice as wide inside a scope clipped to its outline (inside,
 * non-zero) or to the room around it without it (outside, even-odd), as the writers clip it. */
static litryn_result shade_stroke(const litryn_text_svg_graphic *g, litryn_affine map,
                                  litryn_vector *items, litryn_vector *boxes)
{
    litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                             .matrix = map,
                             .width = g->align ? 2 * g->stroke : g->stroke,
                             .miter = g->miter ? g->miter : INT64_C(4) << 32,
                             .cap = g->cap,
                             .join = g->join,
                             .dash_count = g->dash_count,
                             .dash = g->dash};
    if (g->line)
    {
        const litryn_path_segment ends[2] = {
            {.verb = LITRYN_PATH_MOVE, .x = {g->left}, .y = {g->top}},
            {.verb = LITRYN_PATH_LINE, .x = {g->right}, .y = {g->bottom}}};
        TRY(litryn_vector_append(boxes, ends, 2)); /* Within its reservation. */
        it.path = (const litryn_path_segment *)boxes->data + boxes->length - 2;
        it.count = 2;
        return litryn_vector_append(items, &it, 1);
    }
    it.path = g->path ? g->path : g->outline;
    it.count = g->path ? g->path_count : g->outline_count;
    it.dx = g->left;
    it.dy = g->top;
    if (!g->align)
    {
        return litryn_vector_append(items, &it, 1);
    }
    litryn_effect_item clip = {.op = LITRYN_EFFECT_OPEN,
                               .matrix = map,
                               .path = it.path,
                               .count = it.count,
                               .dx = g->left,
                               .dy = g->top,
                               .clipped = true,
                               .opacity = LITRYN_AFFINE_ONE};
    if (g->align == 2)
    {
        /* The room the writers clip to: the extent widened by four widths, around the outline,
         * all relative to the outline's corner. */
        const int64_t room = 4 * g->stroke;
        litryn_path_segment around[5];
        TRY(litryn_path_rectangle_segments(-room, -room, g->right - g->left + room,
                                           g->bottom - g->top + room, around));
        TRY(litryn_vector_append(boxes, around, 5));
        TRY(litryn_vector_append(boxes, it.path, it.count));
        clip.path = (const litryn_path_segment *)boxes->data + boxes->length - 5 - it.count;
        clip.count = 5 + it.count;
        clip.even_odd = true;
    }
    const litryn_effect_item close = {.op = LITRYN_EFFECT_CLOSE};
    TRY(litryn_vector_append(items, &clip, 1));
    TRY(litryn_vector_append(items, &it, 1));
    return litryn_vector_append(items, &close, 1);
}

/* Where a shaded group's refusals stand, as the graph's: its shadow, else its glow, else its
 * feather. */
static litryn_authored_origin shade_at(const litryn_publishing_effect *e)
{
    return e->shade[LITRYN_PUBLISHING_SHADOW].present ? e->shade[LITRYN_PUBLISHING_SHADOW].binding
           : e->shade[LITRYN_PUBLISHING_GLOW].present ? e->shade[LITRYN_PUBLISHING_GLOW].binding
                                                      : e->feather_binding;
}

/* A shaded group's text as the raster reads it: each glyph's outline once per story, face and
 * glyph (`glyphs`, which items point into once it is full), the faces of each story opened when
 * first read. */
typedef struct glyph_entry
{
    size_t story, first, count;
    litryn_u64 face;
    litryn_u32 glyph;
    bool used;
} glyph_entry;

typedef struct shade_text
{
    size_t from, to;      /* The group's frames' lines, [from, to). */
    litryn_vector glyphs; /* litryn_path_segment */
    glyph_entry *table;
    size_t slots;
    litryn_text_svg_outlines **readers; /* One per child, or NULL. */
    size_t reader_count;
    size_t stroke_segments; /* The stroked glyphs' outlines mapped onto their lines (text_items). */
    litryn_vector decoded;  /* shade_pixels: inner effects' pixels, decoded for this raster. */
} shade_text;

typedef struct shade_pixels
{
    unsigned char *rgba;
    size_t bytes;
} shade_pixels;

static void shade_text_release(litryn_native_scene *s, shade_text *x)
{
    for (size_t i = 0; x->readers && i < x->reader_count; ++i)
    {
        litryn_text_svg_outlines_close(x->readers[i]);
    }
    if (x->readers)
    {
        litryn_deallocate(s->allocator, x->readers, x->reader_count * sizeof(*x->readers),
                          _Alignof(litryn_text_svg_outlines *));
    }
    if (x->table)
    {
        litryn_deallocate(s->allocator, x->table, x->slots * sizeof(*x->table),
                          _Alignof(glyph_entry));
    }
    litryn_vector_destroy(&x->glyphs);
    const shade_pixels *decoded = x->decoded.data;
    for (size_t i = 0; i < x->decoded.length; ++i)
    {
        litryn_deallocate(s->allocator, decoded[i].rgba, decoded[i].bytes, 1);
    }
    litryn_vector_destroy(&x->decoded);
    *x = (shade_text){0};
}

/* The display line a scene line is, and its page's records. */
static litryn_glyph_geometry_line scene_line(const litryn_native_scene *s, size_t line,
                                             const litryn_text_display_view **display)
{
    const litryn_native_scene_ref ref =
        ((const litryn_native_scene_line *)s->lines.data)[line].owner;
    *display = &((const child *)s->children.data)[ref.story].display;
    return litryn_text_display_line_at(*display, ref.local);
}

/* Its glyph's outline, read once (litryn_text_svg_glyph_outline). */
static litryn_result glyph_find(shade_text *x, size_t story, litryn_u64 face, litryn_u32 glyph,
                                glyph_entry **out)
{
    size_t at = litryn_hash_slot((story * UINT64_C(0x9e3779b97f4a7c15)) ^ (face << 32) ^ glyph,
                                 x->slots - 1);
    while (x->table[at].used && (x->table[at].story != story || x->table[at].face != face ||
                                 x->table[at].glyph != glyph))
    {
        at = (at + 1) & (x->slots - 1);
    }
    glyph_entry *e = &x->table[at];
    if (!e->used)
    {
        *e = (glyph_entry){
            .story = story, .first = x->glyphs.length, .face = face, .glyph = glyph, .used = true};
        TRY(litryn_text_svg_glyph_outline(x->readers[story], face, glyph, &x->glyphs));
        e->count = x->glyphs.length - e->first;
    }
    *out = e;
    return LITRYN_OK;
}

/* Lines [from, to) as the raster will read them: every outline read and every rule's outline's
 * segments counted (`rules`). Their figures and objects are records of the group's by now
 * (shade_figures). */
static litryn_result text_prepare(paint_stream *t, shade_text *x, size_t from, size_t to,
                                  size_t *rules)
{
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    size_t draws = 0;
    for (size_t l = from; l < to; ++l)
    {
        const litryn_text_display_view *d;
        draws += scene_line(s, l, &d).glyph_count;
    }
    TRY(charge(s, draws));
    x->slots = 2;
    while (x->slots < 2 * draws)
    {
        REQUIRE(x->slots <= SIZE_MAX / 4 / sizeof(glyph_entry));
        x->slots *= 2;
    }
    TRY(litryn_allocate(s->allocator, x->slots * sizeof(*x->table), _Alignof(glyph_entry),
                        (void **)&x->table));
    memset(x->table, 0, x->slots * sizeof(*x->table));
    x->reader_count = s->children.length;
    TRY(litryn_allocate(s->allocator, x->reader_count * sizeof(*x->readers),
                        _Alignof(litryn_text_svg_outlines *), (void **)&x->readers));
    memset(x->readers, 0, x->reader_count * sizeof(*x->readers));
    *rules = 0;
    for (size_t l = from; l < to; ++l)
    {
        const litryn_text_display_view *d;
        const litryn_glyph_geometry_line gl_value = scene_line(s, l, &d), *gl = &gl_value;
        const litryn_text_display_page_records *r = litryn_text_display_records_at(d, gl->page);
        const size_t story = lines[l].owner.story;
        if (!x->readers[story])
        {
            TRY(litryn_text_svg_outlines_open(s->allocator, d, &x->readers[story]));
        }
        for (size_t k = gl->first_glyph; k < gl->first_glyph + gl->glyph_count; ++k)
        {
            const litryn_text_draw draw = litryn_text_display_page_draw(r, k - r->first_draw);
            const litryn_text_draw_style *style = &r->styles[draw.style - r->first_style];
            glyph_entry *entry;
            if (style->materialized_size)
            {
                TRY(glyph_find(x, lines[l].owner.story, draw.geometry.face.value,
                               draw.geometry.glyph, &entry));
                /* A text-stroke strokes this use's outline as set on its line. */
                REQUIRE(entry->count <= SIZE_MAX - x->stroke_segments);
                x->stroke_segments += style->stroke_width > 0 ? entry->count : 0;
            }
        }
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            if (litryn_text_display_rule_at(d, k).page == gl->page &&
                litryn_text_display_rule_at(d, k).line == lines[l].owner.local)
            {
                size_t segments = 0;
                TRY(litryn_text_svg_rule_segments(x->readers[lines[l].owner.story], k, &segments));
                REQUIRE(segments <= SIZE_MAX - *rules);
                *rules += segments;
            }
        }
    }
    return LITRYN_OK;
}

/* A text-stroke as the writers draw it (LANGUAGE §5): the glyph's outline mapped onto its line
 * by the map that sets it (each point exactly, kept in `boxes` within its reservation), stroked
 * there by a round pen `stroke_width` wide whatever the glyph's own scale or turn, joined by
 * `stroke_join` with a miter limit of 4, its subpaths closed, then mapped by `map`. */
static litryn_result glyph_stroke(const litryn_effect_item *fill, const litryn_affine *set,
                                  const litryn_affine *map, const litryn_text_draw_style *style,
                                  litryn_vector *boxes, litryn_vector *items)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    const size_t first = boxes->length;
    for (size_t k = 0; k < fill->count; ++k)
    {
        litryn_path_segment seg = {.verb = fill->path[k].verb};
        REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
        for (size_t q = 0; q < points[seg.verb]; ++q)
        {
            TRY(litryn_affine_apply(set, fill->path[k].x[q], fill->path[k].y[q], &seg.x[q],
                                    &seg.y[q]));
            REQUIRE(seg.x[q] > -(INT64_C(1) << 60) && seg.x[q] < (INT64_C(1) << 60) &&
                    seg.y[q] > -(INT64_C(1) << 60) && seg.y[q] < (INT64_C(1) << 60));
        }
        REQUIRE(boxes->length < boxes->capacity);
        TRY(litryn_vector_append(boxes, &seg, 1)); /* Within its reservation: it never moves. */
    }
    const litryn_effect_item it = {.op = LITRYN_EFFECT_STROKE,
                                   .matrix = *map,
                                   .path = (const litryn_path_segment *)boxes->data + first,
                                   .count = fill->count,
                                   .width = style->stroke_width,
                                   .miter = INT64_C(4) << 32,
                                   .join = style->stroke_join == LITRYN_LINE_JOIN_ROUND   ? 1
                                           : style->stroke_join == LITRYN_LINE_JOIN_BEVEL ? 2
                                                                                          : 0};
    return litryn_vector_append(items, &it, 1);
}

/* Line l's glyphs, each its outline through the map that sets it and a text-stroke's pen around
 * it, then its rules' boxes, at `map`. */
static litryn_result text_items(paint_stream *t, shade_text *x, size_t l, const litryn_affine *map,
                                litryn_vector *items, litryn_vector *boxes)
{
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const litryn_text_display_view *d;
    const litryn_glyph_geometry_line gl_value = scene_line(s, l, &d), *gl = &gl_value;
    const litryn_text_display_page_records *r = litryn_text_display_records_at(d, gl->page);
    for (size_t k = gl->first_glyph; k < gl->first_glyph + gl->glyph_count; ++k)
    {
        TRY(charge(s, 1));
        const litryn_text_draw draw = litryn_text_display_page_draw(r, k - r->first_draw);
        const litryn_text_draw_style *style = &r->styles[draw.style - r->first_style];
        if (!style->materialized_size)
        {
            continue;
        }
        glyph_entry *entry;
        TRY(glyph_find(x, lines[l].owner.story, draw.geometry.face.value, draw.geometry.glyph,
                       &entry));
        if (!entry->count)
        {
            continue; /* An empty glyph: a space. */
        }
        const litryn_glyph_geometry_glyph *g = &draw.geometry;
        litryn_affine set;
        int64_t axes[4];
        litryn_result mapped = LITRYN_OK;
        const bool turned = litryn_text_draw_style_matrix(style, axes, &mapped);
        TRY(mapped);
        TRY(litryn_effect_glyph_map(style->materialized_size, style->units_per_em,
                                    g->horizontal_scale_numerator, g->horizontal_scale_denominator,
                                    turned ? axes : NULL, g->inline_origin, g->block_origin, &set));
        litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                 .path = (const litryn_path_segment *)x->glyphs.data + entry->first,
                                 .count = entry->count,
                                 .glyph_namespace = d->resource_namespace,
                                 .glyph_face = draw.geometry.face.value,
                                 .glyph = draw.geometry.glyph};
        TRY(litryn_affine_multiply(map, &set, &it.matrix));
        TRY(litryn_vector_append(items, &it, 1));
        if (style->stroke_width > 0)
        {
            TRY(glyph_stroke(&it, &set, map, style, boxes, items));
        }
    }
    for (size_t k = 0; k < d->rule_count; ++k)
    {
        if (litryn_text_display_rule_at(d, k).page != gl->page ||
            litryn_text_display_rule_at(d, k).line != lines[l].owner.local)
        {
            continue;
        }
        /* Its box, or a bent rule's outline on a path, as the writers fill it; within its
         * reservation, so it never moves. */
        const size_t first = boxes->length;
        TRY(litryn_text_svg_rule_outline(x->readers[lines[l].owner.story], k, boxes));
        if (boxes->length == first)
        {
            continue; /* A bent rule's piece drawn with the first piece's outline. */
        }
        const litryn_effect_item it = {.op = LITRYN_EFFECT_FILL,
                                       .matrix = *map,
                                       .path = (const litryn_path_segment *)boxes->data + first,
                                       .count = boxes->length - first};
        TRY(litryn_vector_append(items, &it, 1));
    }
    return LITRYN_OK;
}

/* A hard shade's copy of the group's text: what text_items gives the raster, each glyph's outline
 * through the map that sets it and each rule's box, as one filled record (non-zero) in its line's
 * coordinates, `before_line` holding that line until shade_vector places it after every record
 * that precedes the line. No glyph or font is written again: the copy is the shape the text
 * covers, exactly what the raster covers before its blur, and no reader finds its text twice. The
 * segments are kept for the scene's life (litryn_native_scene.outlines), relative to each record's
 * corner as a path record holds them. */
static litryn_result text_copies(paint_stream *t, shade_text *x, litryn_vector *out)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_native_scene *s = t->s;
    const litryn_native_scene_line *lines = s->lines.data;
    const litryn_affine identity = litryn_affine_identity();
    size_t rules = 0; /* Their outlines' segments. */
    for (size_t l = x->from; l < x->to; ++l)
    {
        const litryn_text_display_view *d;
        const litryn_glyph_geometry_line gl_value = scene_line(s, l, &d), *gl = &gl_value;
        for (size_t k = 0; k < d->rule_count; ++k)
        {
            if (litryn_text_display_rule_at(d, k).page == gl->page &&
                litryn_text_display_rule_at(d, k).line == lines[l].owner.local)
            {
                size_t segments = 0;
                TRY(litryn_text_svg_rule_segments(x->readers[lines[l].owner.story], k, &segments));
                REQUIRE(segments <= SIZE_MAX - rules);
                rules += segments;
            }
        }
    }
    litryn_vector items, boxes, starts, kept = {0};
    TRY(litryn_vector_init(&items, s->allocator, sizeof(litryn_effect_item),
                           _Alignof(litryn_effect_item)));
    litryn_result r = litryn_vector_init(&boxes, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&starts, s->allocator, sizeof(size_t), _Alignof(size_t))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&kept, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    /* Reserved once: rules' and strokes' items point into it. */
    REQUIRE(x->stroke_segments <= SIZE_MAX - rules);
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&boxes, rules + x->stroke_segments) : r;
    for (size_t l = x->from; r == LITRYN_OK && l < x->to; ++l)
    {
        r = litryn_vector_append(&starts, &items.length, 1);
        r = r == LITRYN_OK ? text_items(t, x, l, &identity, &items, &boxes) : r;
    }
    r = r == LITRYN_OK ? litryn_vector_append(&starts, &items.length, 1) : r;
    const litryn_effect_item *all = items.data;
    size_t segments = 0;
    for (size_t i = 0; r == LITRYN_OK && i < items.length; ++i)
    {
        r = all[i].count <= SIZE_MAX - segments ? LITRYN_OK : LITRYN_ERROR_LIMIT;
        segments += r == LITRYN_OK ? all[i].count : 0;
    }
    r = r == LITRYN_OK ? litryn_vector_reserve_exact(&kept, segments) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(out, items.length) : r;
    r = r == LITRYN_OK ? litryn_vector_reserve(&s->outlines, s->outlines.length + 1) : r;
    const size_t *start = starts.data;
    for (size_t l = x->from; r == LITRYN_OK && l < x->to; ++l)
    {
        for (size_t i = start[l - x->from]; r == LITRYN_OK && i < start[l - x->from + 1]; ++i)
        {
            const litryn_effect_item *it = &all[i];
            REQUIRE((it->op == LITRYN_EFFECT_FILL || it->op == LITRYN_EFFECT_STROKE) && !it->dx &&
                    !it->dy);
            const size_t first = kept.length;
            int64_t box[4] = {INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
            for (size_t k = 0; r == LITRYN_OK && k < it->count; ++k)
            {
                litryn_path_segment seg = {.verb = it->path[k].verb};
                REQUIRE((unsigned)seg.verb <= LITRYN_PATH_CLOSE);
                for (size_t q = 0; r == LITRYN_OK && q < points[seg.verb]; ++q)
                {
                    r = litryn_affine_apply(&it->matrix, it->path[k].x[q], it->path[k].y[q],
                                            &seg.x[q], &seg.y[q]);
                    r = r == LITRYN_OK && seg.x[q] > -(INT64_C(1) << 60) &&
                                seg.x[q] < (INT64_C(1) << 60) && seg.y[q] > -(INT64_C(1) << 60) &&
                                seg.y[q] < (INT64_C(1) << 60)
                            ? r
                            : LITRYN_ERROR_LIMIT;
                    box[0] = seg.x[q] < box[0] ? seg.x[q] : box[0];
                    box[1] = seg.y[q] < box[1] ? seg.y[q] : box[1];
                    box[2] = seg.x[q] > box[2] ? seg.x[q] : box[2];
                    box[3] = seg.y[q] > box[3] ? seg.y[q] : box[3];
                }
                r = r == LITRYN_OK ? litryn_vector_append(&kept, &seg, 1) : r; /* Reserved. */
            }
            if (r != LITRYN_OK || box[0] > box[2])
            {
                continue; /* Nothing but a close: nothing to fill. */
            }
            litryn_path_segment *held = (litryn_path_segment *)kept.data + first;
            for (size_t k = 0; k < it->count; ++k)
            {
                for (size_t q = 0; q < points[held[k].verb]; ++q)
                {
                    held[k].x[q] -= box[0];
                    held[k].y[q] -= box[1];
                }
            }
            /* A text-stroke's copy strokes the same outline with the same pen. */
            const bool stroke = it->op == LITRYN_EFFECT_STROKE;
            const litryn_text_svg_graphic copy = {.op = LITRYN_TEXT_SVG_PAINT,
                                                  .page = t->page,
                                                  .before_line = l,
                                                  .left = box[0],
                                                  .top = box[1],
                                                  .right = box[2],
                                                  .bottom = box[3],
                                                  .path = held,
                                                  .path_count = it->count,
                                                  .outlined = stroke,
                                                  .stroke = stroke ? it->width : 0,
                                                  .join = stroke ? it->join : 0,
                                                  .miter = stroke ? it->miter : 0};
            r = litryn_vector_append(out, &copy, 1); /* Reserved. */
        }
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_append(&s->outlines, &kept, 1); /* Reserved: it owns the segments now. */
        kept = (litryn_vector){0};
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&starts);
    litryn_vector_destroy(&boxes);
    litryn_vector_destroy(&items);
    return r;
}

/* Whether an image record covers by its alpha: a PNG that can be transparent (its header has an
 * alpha channel or a tRNS chunk), or a TIFF that is somewhere not opaque. */
static bool image_alpha_covers(const litryn_text_svg_graphic *g)
{
    litryn_png_header header = {0};
    return g->image.encoded &&
           ((g->image.format == LITRYN_TEXT_SVG_PNG &&
             litryn_png_header_read(g->image.encoded, g->image.bytes, &header) == LITRYN_OK &&
             header.transparent) ||
            (g->image.format == LITRYN_TEXT_SVG_TIFF && !g->image.opaque));
}

/* A shaded group's content as the raster reads it: its records from its inner scope on, each scope
 * mapped into the group's parent's coordinates, each filled shape and image as an outline, each
 * stroke as a stroke (shade_stroke), and the text of its frames' lines where the writers paint it,
 * after every record that precedes the line (each glyph's outline, each rule's box: text_items).
 * The graph admitted only these (shade_rows in publishing.c); a stroke whose map skews its pen is
 * the raster's to map (litryn_effect_coverage). What only a figure or an object in the text can
 * bring (shade_figures) is vetted here as the graph vets the rest: a mask, a placed PDF page or
 * SVG, and under a hard shade a PNG that can be transparent, refused at the option. */
static litryn_result shade_items(paint_stream *t, const litryn_publishing_effect *e, shade_text *x,
                                 litryn_vector *items, litryn_vector *boxes)
{
    litryn_native_scene *s = t->s;
    const litryn_text_svg_graphic *records = s->graphics.data;
    const size_t end = s->graphics.length;
    size_t room = 0; /* Segments made here: rectangles, lines, an outside stroke's clip. */
    for (size_t i = t->shade_inner; i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &records[i];
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            continue;
        }
        const size_t own = g->path ? g->path_count : g->outline_count;
        room += g->line ? 2 : !own ? 5 : 0;
        room += g->outlined && g->align == 2 ? 5 + own : 0;
    }
    /* The lines between the inner scope's records are the group's frames'. */
    size_t line = records[t->shade_inner].before_line;
    const size_t last = records[end - 1].before_line;
    REQUIRE(line <= last && last <= s->lines.length);
    x->from = line;
    x->to = last;
    if (line < last)
    {
        size_t rules = 0;
        TRY(text_prepare(t, x, line, last, &rules));
        REQUIRE(rules <= SIZE_MAX - room && x->stroke_segments <= SIZE_MAX - room - rules);
        room += rules + x->stroke_segments;
    }
    /* Reserved once: items point into it. */
    TRY(litryn_vector_reserve_exact(boxes, room));
    litryn_affine maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 8];
    size_t depth = 0;
    maps[0] = t->shade_device ? t->shade_map : litryn_affine_identity();
    for (size_t i = t->shade_inner; i < end; ++i)
    {
        TRY(charge(s, 1));
        const litryn_text_svg_graphic *g = &records[i];
        for (; line < g->before_line; ++line)
        {
            TRY(text_items(t, x, line, &maps[depth], items, boxes));
        }
        litryn_effect_item it = {.op = LITRYN_EFFECT_FILL, .matrix = maps[depth]};
        if (g->op == LITRYN_TEXT_SVG_PAINT && g->image.encoded &&
            g->image.format == LITRYN_TEXT_SVG_PDF)
        {
            /* A placed PDF page, whose content this does not read: only an object in the text
             * brings one here. */
            return litryn_native_scene_effect_refused(t, shade_at(e),
                                                      LITRYN_PUBLISHING_HINT_EFFECT_CONTENT);
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            /* A mask's body paints in the coordinates of the scope it masks, the OPEN right after
             * its close: its alpha is that scope's mask. */
            size_t close = i + 1;
            for (size_t nested = 0; close < end; ++close)
            {
                const unsigned op = records[close].op;
                nested += op == LITRYN_TEXT_SVG_MASK_OPEN || op == LITRYN_TEXT_SVG_OPEN;
                if ((op == LITRYN_TEXT_SVG_MASK_CLOSE || op == LITRYN_TEXT_SVG_CLOSE) && !nested--)
                {
                    break;
                }
            }
            REQUIRE(close + 1 < end && records[close].op == LITRYN_TEXT_SVG_MASK_CLOSE &&
                    records[close + 1].op == LITRYN_TEXT_SVG_OPEN &&
                    records[close + 1].scope.mask == g->source + 1);
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            TRY(litryn_affine_multiply(&maps[depth], &records[close + 1].scope.matrix,
                                       &maps[depth + 1]));
            ++depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_MASK};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_OPEN)
        {
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            TRY(litryn_affine_multiply(&maps[depth], &g->scope.matrix, &maps[depth + 1]));
            ++depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_OPEN,
                                      .matrix = maps[depth],
                                      .path = g->scope.clip,
                                      .count = g->scope.clip_count,
                                      .clipped = g->scope.clipped,
                                      .even_odd = g->scope.clip_even_odd,
                                      .masked = g->scope.mask != 0,
                                      .opacity = g->scope.opacity};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            REQUIRE(depth);
            --depth;
            it = (litryn_effect_item){.op = LITRYN_EFFECT_CLOSE};
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        REQUIRE(g->op == LITRYN_TEXT_SVG_PAINT);
        if (g->image.encoded && g->image.format == LITRYN_TEXT_SVG_DRAWING)
        {
            continue; /* A placed SVG's place: its drawing is the records after it. */
        }
        if (g->outlined || g->line)
        {
            TRY(shade_stroke(g, maps[depth], items, boxes));
            continue;
        }
        if (g->path || g->outline_count)
        {
            /* An outline held relative to the record's corner. */
            it.path = g->path ? g->path : g->outline;
            it.count = g->path ? g->path_count : g->outline_count;
            it.dx = g->left;
            it.dy = g->top;
            it.even_odd = g->even_odd;
            TRY(litryn_vector_append(items, &it, 1));
            continue;
        }
        int64_t r[4] = {g->left, g->top, g->right, g->bottom};
        if (image_alpha_covers(g))
        {
            /* A PNG that can be transparent, or a TIFF that is: its alpha, the samples the PDF's
             * soft mask holds, decoded for the effect and kept with its file. */
            const unsigned char *rgba = g->image.rgba;
            size_t pixel_bytes = g->image.pixel_bytes;
            if (!rgba && g->image.interpolate)
            {
                /* An inner effect's pixels: its PNG decoded, kept until this raster is done. */
                shade_pixels decoded = {0};
                const litryn_effect_pixels png = {.png = (unsigned char *)g->image.encoded,
                                                  .png_bytes = g->image.bytes};
                TRY(litryn_vector_reserve(&x->decoded, x->decoded.length + 1));
                TRY(litryn_effect_pixels_decode(s->allocator, &png, g->image.width, g->image.height,
                                                &decoded.rgba));
                decoded.bytes = (size_t)g->image.width * g->image.height * 4; /* It fit. */
                TRY(litryn_vector_append(&x->decoded, &decoded, 1));          /* Reserved. */
                rgba = decoded.rgba;
                pixel_bytes = decoded.bytes;
            }
#if LITRYN_NATIVE_RASTER
            if (!rgba)
            {
                litryn_raster_image *owner = NULL;
                litryn_raster_view resource;
                TRY(litryn_native_scene_bank_image(t, g->image.digest, &owner, &resource));
                TRY(litryn_raster_image_pixels(owner, &rgba));
                litryn_raster_image_pixels_release(owner, true); /* Kept: stays valid. */
            }
#endif
            REQUIRE(rgba && pixel_bytes == (size_t)g->image.width * g->image.height * 4);
            it.op = LITRYN_EFFECT_IMAGE;
            it.pixels = rgba;
            it.pixel_width = g->image.width;
            it.pixel_height = g->image.height;
            it.orientation = g->image.colour.orientation;
            it.digest = g->image.digest;
            memcpy(it.place, g->image.image, sizeof(it.place));
        }
        if (g->image.encoded)
        {
            /* An opaque image covers what shows of it: its window over its rectangle. */
            const litryn_text_svg_image *im = &g->image;
            REQUIRE(im->format == LITRYN_TEXT_SVG_PNG || im->format == LITRYN_TEXT_SVG_JPEG ||
                    im->format == LITRYN_TEXT_SVG_TIFF);
            for (size_t k = 0; k < 2; ++k)
            {
                r[k] = im->clip[k] > im->image[k] ? im->clip[k] : im->image[k];
                r[k + 2] = im->clip[k + 2] < im->image[k + 2] ? im->clip[k + 2] : im->image[k + 2];
            }
        }
        if (r[0] >= r[2] || r[1] >= r[3])
        {
            continue;
        }
        litryn_path_segment box[5];
        TRY(litryn_path_rectangle_segments(r[0], r[1], r[2], r[3], box));
        TRY(litryn_vector_append(boxes, box, 5)); /* Within its reservation: it never moves. */
        it.path = (const litryn_path_segment *)boxes->data + boxes->length - 5;
        it.count = 5;
        TRY(litryn_vector_append(items, &it, 1));
    }
    REQUIRE(!depth);
    return LITRYN_OK;
}

void litryn_native_scene_block_release(effect_block *b)
{
    if (b && !--b->references)
    {
        const litryn_allocator a = b->allocator;
        litryn_effect_pixels_release(a, &b->pixels);
        litryn_deallocate(a, b, sizeof(*b), _Alignof(effect_block));
    }
}

typedef struct effect_entry
{
    unsigned char *key;
    size_t key_length, generation;
    effect_block *block;
} effect_entry;

litryn_result litryn_effect_cache_create(litryn_allocator a, size_t limit,
                                         litryn_effect_cache **out)
{
    REQUIRE(litryn_allocator_is_valid(a) && out);
    litryn_effect_cache *c = NULL;
    TRY(litryn_allocate(a, sizeof(*c), _Alignof(litryn_effect_cache), (void **)&c));
    *c = (litryn_effect_cache){.allocator = a, .limit = limit};
    const litryn_result r =
        litryn_vector_init(&c->entries, a, sizeof(effect_entry), _Alignof(effect_entry));
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, c, sizeof(*c), _Alignof(litryn_effect_cache));
        return r;
    }
    *out = c;
    return LITRYN_OK;
}

static void entry_drop(litryn_effect_cache *c, effect_entry *e)
{
    c->bytes -= e->block->pixels.png_bytes;
    litryn_native_scene_block_release(e->block);
    litryn_deallocate(c->allocator, e->key, e->key_length, 1);
}

void litryn_effect_cache_destroy(litryn_effect_cache *c)
{
    if (!c)
    {
        return;
    }
    effect_entry *entries = c->entries.data;
    for (size_t i = 0; i < c->entries.length; ++i)
    {
        entry_drop(c, &entries[i]);
    }
    litryn_vector_destroy(&c->entries);
    litryn_deallocate(c->allocator, c, sizeof(*c), _Alignof(litryn_effect_cache));
}

void litryn_effect_cache_counts(const litryn_effect_cache *c, size_t *hits, size_t *misses,
                                size_t *entries)
{
    *hits = c ? c->hits : 0;
    *misses = c ? c->misses : 0;
    *entries = c ? c->entries.length : 0;
}

/* A scene's build begins: what it uses from here is this generation's. */
void litryn_native_scene_cache_begin(litryn_effect_cache *c)
{
    if (c)
    {
        ++c->generation;
    }
}

/* A scene's build ended well: entries it did not use go. */
void litryn_native_scene_cache_sweep(litryn_effect_cache *c)
{
    if (!c)
    {
        return;
    }
    effect_entry *entries = c->entries.data;
    size_t kept = 0;
    for (size_t i = 0; i < c->entries.length; ++i)
    {
        if (entries[i].generation == c->generation)
        {
            entries[kept++] = entries[i];
        }
        else
        {
            entry_drop(c, &entries[i]);
        }
    }
    c->entries.length = kept;
}

static litryn_result key_words(litryn_vector *key, const int64_t *words, size_t count)
{
    return litryn_vector_append(key, words, count * sizeof(*words));
}

/* Everything an effect's pixels are made of, as exact bytes: each item's operation, map, offset,
 * rule, clip, opacity and outline, then the grid, the paint and the opacity. A glyph's outline is
 * its identity (litryn_effect_item.glyph_namespace, face and glyph), a few words where its
 * segments would be hundreds: its namespace names its font's bytes for the cache's owner's life,
 * since the session issues each font set its own and never reuses one. */
static litryn_result effect_key(litryn_vector *key, const litryn_effect_item *items, size_t count,
                                const litryn_effect_grid *g, const unsigned rgb[3], int64_t opacity)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    litryn_vector_clear(key);
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_effect_item *it = &items[i];
        const int64_t head[] = {it->op,
                                it->matrix.a,
                                it->matrix.b,
                                it->matrix.c,
                                it->matrix.d,
                                it->matrix.e,
                                it->matrix.f,
                                it->dx,
                                it->dy,
                                it->even_odd,
                                it->clipped,
                                it->masked,
                                it->opacity,
                                (int64_t)it->count,
                                it->width,
                                it->miter,
                                it->cap,
                                it->join,
                                (int64_t)it->dash_count,
                                it->glyph_namespace != 0};
        TRY(key_words(key, head, sizeof(head) / sizeof(head[0])));
        TRY(key_words(key, it->dash, it->dash_count));
        if (it->glyph_namespace)
        {
            const int64_t glyph[] = {(int64_t)it->glyph_namespace, (int64_t)it->glyph_face,
                                     it->glyph};
            TRY(key_words(key, glyph, sizeof(glyph) / sizeof(glyph[0])));
            continue;
        }
        if (it->op == LITRYN_EFFECT_IMAGE)
        {
            /* An image by its file, its size, its orientation and its place: every field the
             * raster reads, though the file's bytes decide the rest. */
            const int64_t image[] = {it->pixel_width, it->pixel_height, it->orientation,
                                     it->place[0],    it->place[1],     it->place[2],
                                     it->place[3]};
            TRY(key_words(key, image, sizeof(image) / sizeof(image[0])));
            TRY(litryn_vector_append(key, it->digest, 32));
        }
        for (size_t k = 0; k < it->count; ++k)
        {
            const litryn_path_segment *seg = &it->path[k];
            int64_t at[7] = {seg->verb};
            for (size_t p = 0; p < points[seg->verb]; ++p)
            {
                at[1 + 2 * p] = seg->x[p];
                at[2 + 2 * p] = seg->y[p];
            }
            TRY(key_words(key, at, 7));
        }
    }
    const int64_t tail[] = {g->origin[0], g->origin[1], g->step, g->box, g->width,
                            g->height,    rgb[0],       rgb[1],  rgb[2], opacity};
    return key_words(key, tail, sizeof(tail) / sizeof(tail[0]));
}

/* An effect's pixels: kept ones whose key is this one's, or computed (and kept when there is room
 * and a cache). `verify` computes them cold all the same and refuses a difference. */
static litryn_result effect_render(litryn_allocator a, const litryn_vector *items,
                                   const litryn_effect_grid *grid, const unsigned rgb[3],
                                   int64_t opacity, bool feather, litryn_effect_pixels *out)
{
    return feather ? litryn_effect_render_feather(a, items->data, items->length, grid, out)
                   : litryn_effect_render(a, items->data, items->length, grid, rgb, opacity, out);
}

static litryn_result effect_pixels(litryn_native_scene *s, const litryn_vector *items,
                                   const litryn_effect_grid *grid, const unsigned rgb[3],
                                   int64_t opacity, bool feather, litryn_vector *key,
                                   effect_block **out)
{
    litryn_effect_cache *c = s->effect_cache;
    if (c)
    {
        TRY(effect_key(key, items->data, items->length, grid, rgb, opacity));
        const int64_t kind = feather;
        TRY(key_words(key, &kind, 1));
        effect_entry *entries = c->entries.data;
        for (size_t i = 0; i < c->entries.length; ++i)
        {
            if (entries[i].key_length != key->length ||
                memcmp(entries[i].key, key->data, key->length))
            {
                continue;
            }
            if (s->effect_verify)
            {
                litryn_effect_pixels cold = {0};
                TRY(effect_render(s->allocator, items, grid, rgb, opacity, feather, &cold));
                const litryn_effect_pixels *kept = &entries[i].block->pixels;
                const bool same = cold.png_bytes == kept->png_bytes &&
                                  !memcmp(cold.png, kept->png, cold.png_bytes);
                litryn_effect_pixels_release(s->allocator, &cold);
                REQUIRE(same);
            }
            entries[i].generation = c->generation;
            ++entries[i].block->references;
            ++c->hits;
            *out = entries[i].block;
            return LITRYN_OK;
        }
    }
    /* Kept pixels are the cache owner's memory; a scene's own are charged to the scene. */
    const litryn_allocator a = c ? c->allocator : s->allocator;
    effect_block *b = NULL;
    TRY(litryn_allocate(a, sizeof(*b), _Alignof(effect_block), (void **)&b));
    *b = (effect_block){.references = 1, .allocator = a};
    litryn_result r = effect_render(a, items, grid, rgb, opacity, feather, &b->pixels);
    r = r == LITRYN_OK ? litryn_resource_digest(b->pixels.png, b->pixels.png_bytes, b->digest) : r;
    if (r != LITRYN_OK)
    {
        litryn_effect_pixels_release(a, &b->pixels);
        litryn_deallocate(a, b, sizeof(*b), _Alignof(effect_block));
        return r;
    }
    if (c)
    {
        ++c->misses;
        const size_t bytes = b->pixels.png_bytes;
        effect_entry e = {.key_length = key->length, .generation = c->generation, .block = b};
        if (bytes <= c->limit - c->bytes &&
            litryn_allocate(c->allocator, key->length, 1, (void **)&e.key) == LITRYN_OK)
        {
            memcpy(e.key, key->data, key->length);
            ++b->references;
            if (litryn_vector_append(&c->entries, &e, 1) == LITRYN_OK)
            {
                c->bytes += bytes;
            }
            else
            {
                --b->references;
                litryn_deallocate(c->allocator, e.key, e.key_length, 1);
            }
        }
    }
    *out = b;
    return LITRYN_OK;
}

/* How many records a hard copy makes of record g (shade_vector), `body` inside a mask's body:
 * there one, as it is; a placed SVG's place none (its drawing is the records after it); an image
 * that covers by its alpha six (its rectangle in the paint through a mask of the image itself);
 * anything else one. */
static size_t copy_count(const litryn_text_svg_graphic *g, bool body)
{
    if (body || g->op != LITRYN_TEXT_SVG_PAINT || !g->image.encoded)
    {
        return 1;
    }
    return g->image.format == LITRYN_TEXT_SVG_DRAWING ? 0 : image_alpha_covers(g) ? 6 : 1;
}

/* Track a mask's body through records: `depth` the scopes and definitions open, `body` the depth of
 * the outermost definition open, or zero. Returns whether g stands inside a body (its definition's
 * own MASK_OPEN and MASK_CLOSE included). */
static bool body_step(const litryn_text_svg_graphic *g, size_t *depth, size_t *body)
{
    if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
    {
        ++*depth;
        *body = !*body && g->op == LITRYN_TEXT_SVG_MASK_OPEN ? *depth : *body;
        return *body != 0;
    }
    if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
    {
        const bool inside = *body != 0;
        *body = *body == *depth ? 0 : *body;
        --*depth;
        return inside;
    }
    return *body != 0;
}

static litryn_result shade_copies(paint_stream *, size_t, const litryn_publishing_shade *,
                                  const litryn_vector *, size_t, unsigned *, size_t);

/* A hard shade (blur 0) as vector, exactly: the image record open_group left at `slot` becomes a
 * scope moved by the shade's offset at its opacity, holding a copy of the group's content as
 * painted (from its inner scope, or its own mask's definition, on), each fill and stroke in the
 * shade's paint (its ink, of any space), each opaque image the rectangle of what shows of it, an
 * image that covers by its alpha that rectangle in the paint through a mask of the image itself,
 * each scope's clip, opacity and transform kept and its blend dropped (a blend changes colour,
 * never alpha), each mask's definition copied as it is under an ordinal of its own (a mask reads
 * alpha alone), and the text of its frames' lines (`text`, text_copies) after every record that
 * precedes each line, as the raster reads it. One flat colour through the same scopes and masks is
 * the content's coverage, the raster's own formula without the blur. Every copy stands before the
 * group's own lines, as its slot does, so no line of the group paints inside it, and no copy is a
 * figure. Every later record moves along; each copy that paints takes a source of its own, so
 * nothing selects it as the object. */
static litryn_result shade_vector(paint_stream *t, size_t slot,
                                  const litryn_publishing_shade *shade, const litryn_vector *text)
{
    litryn_native_scene *s = t->s;
    const size_t first = t->shade_inner, end = s->graphics.length;
    REQUIRE(slot < first && first < end);
    /* The copies, the text's among them, then the scope's close. */
    size_t added = text->length + 1, depth = 0, body = 0, defined = 0;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &((const litryn_text_svg_graphic *)s->graphics.data)[i];
        const size_t n = copy_count(g, body_step(g, &depth, &body));
        REQUIRE(added <= SIZE_MAX - n);
        added += n;
        defined =
            g->op == LITRYN_TEXT_SVG_MASK_OPEN && g->source >= defined ? g->source + 1 : defined;
    }
    REQUIRE(!depth && !body);
    /* Each mask defined in the content, by its ordinal, and its copy's. */
    litryn_vector renaming;
    TRY(litryn_vector_init(&renaming, s->allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result r = litryn_vector_reserve(&renaming, defined);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&renaming);
        return r;
    }
    unsigned *renamed = renaming.data;
    if (defined)
    {
        memset(renamed, 0, defined * sizeof(*renamed));
    }
    r = shade_copies(t, slot, shade, text, added, renamed, defined);
    litryn_vector_destroy(&renaming);
    return r;
}

/* shade_vector's copies, `added` records, each mask defined in the content renamed in `renamed`
 * (`defined` entries, by its ordinal less one). */
static litryn_result shade_copies(paint_stream *t, size_t slot,
                                  const litryn_publishing_shade *shade, const litryn_vector *text,
                                  size_t added, unsigned *renamed, size_t defined)
{
    litryn_native_scene *s = t->s;
    const size_t first = t->shade_inner, end = s->graphics.length;
    const litryn_text_svg_graphic *letters = text->data;
    size_t depth = 0, body = 0;
    size_t counted = 0;
    TRY(records(s, added, &counted));
    TRY(charge(s, added));
    REQUIRE(end <= SIZE_MAX - added);
    TRY(litryn_vector_reserve(&s->graphics, end + added));
    litryn_text_svg_graphic *all = s->graphics.data;
    memmove(all + slot + 1 + added, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + added;
    const size_t from = first + added; /* The content, moved. */
    const litryn_text_svg_graphic waiting = all[slot];
    const litryn_text_svg_graphic base = {
        .page = waiting.page, .before_line = waiting.before_line, .omitted = waiting.omitted};
    size_t letter = 0, at = slot + 1;
    for (size_t i = 0; i < end - first; ++i)
    {
        litryn_text_svg_graphic copy = all[from + i];
        const bool inside = body_step(&copy, &depth, &body);
        for (; letter < text->length && letters[letter].before_line < copy.before_line; ++letter)
        {
            litryn_text_svg_graphic glyph = letters[letter];
            memcpy(glyph.rgb, shade->rgb, sizeof(glyph.rgb));
            glyph.ink = shade->ink;
            glyph.source = t->next_source++;
            glyph.before_line = waiting.before_line;
            glyph.omitted = waiting.omitted;
            all[at++] = glyph;
        }
        const size_t n = copy_count(&copy, inside);
        if (!n)
        {
            continue;
        }
        if (copy.op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(copy.source < defined && t->masks < UINT_MAX);
            renamed[copy.source] = ++t->masks;
            copy.source = t->masks - 1; /* Its ordinal until the page's records are in order. */
        }
        else if (copy.op == LITRYN_TEXT_SVG_OPEN)
        {
            REQUIRE(!copy.scope.mask ||
                    (copy.scope.mask <= defined && renamed[copy.scope.mask - 1]));
            copy.scope.mask = copy.scope.mask ? renamed[copy.scope.mask - 1] : 0;
            copy.scope.figure = copy.scope.figure_story = copy.scope.object = copy.scope.free = 0;
            memset(copy.scope.figure_story_id, 0, sizeof(copy.scope.figure_story_id));
            if (!inside)
            {
                copy.scope.blend = LITRYN_PUBLISHING_BLEND_NORMAL;
                copy.scope.isolated = false;
            }
        }
        else if (copy.op == LITRYN_TEXT_SVG_PAINT)
        {
            copy.source = t->next_source++;
        }
        copy.before_line = waiting.before_line;
        copy.figure = false;
        copy.omitted = waiting.omitted;
        if (inside || copy.op != LITRYN_TEXT_SVG_PAINT)
        {
            all[at++] = copy; /* A mask's body, a scope or a definition: as it is. */
            continue;
        }
        litryn_text_svg_graphic fill = copy;
        if (copy.image.encoded)
        {
            /* What shows of an image: its window over its rectangle. */
            const litryn_text_svg_image *im = &copy.image;
            int64_t r[4];
            for (size_t k = 0; k < 2; ++k)
            {
                r[k] = im->clip[k] > im->image[k] ? im->clip[k] : im->image[k];
                r[k + 2] = im->clip[k + 2] < im->image[k + 2] ? im->clip[k + 2] : im->image[k + 2];
            }
            fill.image = (litryn_text_svg_image){0};
            fill.left = r[0];
            fill.top = r[1];
            fill.right = r[2] > r[0] ? r[2] : r[0];
            fill.bottom = r[3] > r[1] ? r[3] : r[1];
            fill.path = NULL;
            fill.path_count = fill.outline_count = 0;
        }
        memcpy(fill.rgb, shade->rgb, sizeof(fill.rgb));
        fill.ink = shade->ink;
        fill.gradient = (litryn_text_svg_gradient){0};
        fill.overprint = false;
        if (n == 1)
        {
            all[at++] = fill;
            continue;
        }
        /* An image that covers by its alpha: the rectangle in the paint through a mask of the
         * image itself, as a blurred shade's ink paints through its pixels (slot_inked). */
        REQUIRE(n == 6 && t->masks < UINT_MAX);
        const unsigned mask = ++t->masks;
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_MASK_OPEN;
        all[at++].source = mask - 1;
        all[at++] = copy;
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_MASK_CLOSE;
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_OPEN;
        all[at++].scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                                  .opacity = LITRYN_AFFINE_ONE,
                                                  .mask = mask,
                                                  .ink_group = true};
        fill.source = t->next_source++;
        all[at++] = fill;
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_CLOSE;
    }
    REQUIRE(letter == text->length && at == slot + added);
    litryn_text_svg_graphic *open = &all[slot];
    *open = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                      .page = waiting.page,
                                      .before_line = waiting.before_line,
                                      .figure = waiting.figure,
                                      .omitted = waiting.omitted};
    open->scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                          .opacity = shade->opacity_fixed};
    open->scope.matrix.e = shade->offset_units[0];
    open->scope.matrix.f = shade->offset_units[1];
    all[slot + added] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                                  .page = waiting.page,
                                                  .before_line = waiting.before_line,
                                                  .figure = waiting.figure,
                                                  .omitted = waiting.omitted};
    /* What is held past the slot moved along. */
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? added : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        t->shade_images[k] +=
            t->shade_images[k] != SIZE_MAX && t->shade_images[k] > slot ? added : 0;
    }
    t->shade_inner += added;
    return LITRYN_OK;
}

/* Where items paint, in raster space: every point of every outline through its map, and a
 * stroke's widened by five of its widths there (a miter at limit 4, a square cap, an outside
 * stroke twice as wide: the graph's reach), the width mapped by |a| + |b|, which no round pen's
 * scale exceeds, or by |a| + |b| + |c| + |d| for a pen the map skews, which bounds its ellipse's
 * reach along either axis. *any is false when nothing paints. */
static litryn_result items_bounds(const litryn_vector *items, int64_t box[4], bool *any)
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    const litryn_effect_item *all = items->data;
    *any = false;
    box[0] = box[1] = INT64_MAX;
    box[2] = box[3] = INT64_MIN;
    size_t depth = 0, body = 0; /* body: the depth of the outermost mask's body open, or 0. */
    for (size_t i = 0; i < items->length; ++i)
    {
        const litryn_effect_item *it = &all[i];
        if (it->op == LITRYN_EFFECT_OPEN || it->op == LITRYN_EFFECT_MASK)
        {
            ++depth;
            body = !body && it->op == LITRYN_EFFECT_MASK ? depth : body;
            continue; /* A clip and a mask only take away. */
        }
        if (it->op == LITRYN_EFFECT_CLOSE)
        {
            body = body == depth ? 0 : body;
            --depth;
            continue;
        }
        if (body)
        {
            continue; /* A mask's body paints nothing itself. */
        }
        litryn_u64 reach = 0;
        if (it->op == LITRYN_EFFECT_STROKE)
        {
            const litryn_u64 a = (litryn_u64)(it->matrix.a < 0 ? -it->matrix.a : it->matrix.a);
            litryn_u64 b = (litryn_u64)(it->matrix.b < 0 ? -it->matrix.b : it->matrix.b);
            if (!litryn_effect_round_pen(&it->matrix))
            {
                const litryn_u64 c = (litryn_u64)(it->matrix.c < 0 ? -it->matrix.c : it->matrix.c);
                const litryn_u64 d = (litryn_u64)(it->matrix.d < 0 ? -it->matrix.d : it->matrix.d);
                REQUIRE(b + c >= b && b + c + d >= b + c);
                b += c + d;
            }
            litryn_u64 rest = 0;
            REQUIRE(it->width >= 0 && it->width <= (INT64_C(1) << 44) && a + b >= a);
            TRY(litryn_integer_product_ratio(5 * (litryn_u64)it->width, a + b, LITRYN_AFFINE_ONE,
                                             &reach, &rest));
            reach += 1;
            REQUIRE(reach < (UINT64_C(1) << 60));
        }
        for (size_t k = 0; k < it->count; ++k)
        {
            const litryn_path_segment *seg = &it->path[k];
            REQUIRE((unsigned)seg->verb <= LITRYN_PATH_CLOSE);
            for (size_t q = 0; q < points[seg->verb]; ++q)
            {
                int64_t x, y;
                REQUIRE(seg->x[q] > -(INT64_C(1) << 60) && seg->x[q] < (INT64_C(1) << 60) &&
                        seg->y[q] > -(INT64_C(1) << 60) && seg->y[q] < (INT64_C(1) << 60) &&
                        it->dx > -(INT64_C(1) << 60) && it->dx < (INT64_C(1) << 60) &&
                        it->dy > -(INT64_C(1) << 60) && it->dy < (INT64_C(1) << 60));
                TRY(litryn_affine_apply(&it->matrix, seg->x[q] + it->dx, seg->y[q] + it->dy, &x,
                                        &y));
                REQUIRE(x > -(INT64_C(1) << 60) && x < (INT64_C(1) << 60) &&
                        y > -(INT64_C(1) << 60) && y < (INT64_C(1) << 60));
                const int64_t r = (int64_t)reach;
                box[0] = x - r < box[0] ? x - r : box[0];
                box[1] = y - r < box[1] ? y - r : box[1];
                box[2] = x + r > box[2] ? x + r : box[2];
                box[3] = y + r > box[3] ? y + r : box[3];
                *any = true;
            }
        }
    }
    return LITRYN_OK;
}

/* A waiting image record with nothing to show: an empty scope instead, its close after it. */
static litryn_result slot_empty(paint_stream *t, size_t slot)
{
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 1, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + 1));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 2, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + 1;
    const litryn_text_svg_graphic waiting = all[slot];
    all[slot] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                          .page = waiting.page,
                                          .before_line = waiting.before_line,
                                          .figure = waiting.figure,
                                          .omitted = waiting.omitted};
    all[slot].scope =
        (litryn_text_svg_scope){.matrix = litryn_affine_identity(), .opacity = LITRYN_AFFINE_ONE};
    all[slot + 1] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                              .page = waiting.page,
                                              .before_line = waiting.before_line,
                                              .figure = waiting.figure,
                                              .omitted = waiting.omitted};
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        t->shade_images[k] += t->shade_images[k] != SIZE_MAX && t->shade_images[k] > slot;
    }
    t->shade_inner += 1;
    return LITRYN_OK;
}

/* A waiting image record placed in page space, inside a scope whose map is `inverse` (the page's
 * back to the parent's coordinates): the scope opens before it and closes after it. */
static litryn_result slot_wrap(paint_stream *t, size_t slot, const litryn_affine *inverse)
{
    litryn_native_scene *s = t->s;
    size_t counted = 0;
    TRY(records(s, 2, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + 2));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 3, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + 2;
    const litryn_text_svg_graphic image = all[slot];
    all[slot] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_OPEN,
                                          .page = image.page,
                                          .before_line = image.before_line,
                                          .figure = image.figure,
                                          .omitted = image.omitted};
    all[slot].scope = (litryn_text_svg_scope){.matrix = *inverse, .opacity = LITRYN_AFFINE_ONE};
    all[slot + 1] = image;
    all[slot + 2] = (litryn_text_svg_graphic){.op = LITRYN_TEXT_SVG_CLOSE,
                                              .page = image.page,
                                              .before_line = image.before_line,
                                              .figure = image.figure,
                                              .omitted = image.omitted};
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? 2 : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        size_t *at = &t->shade_images[k];
        *at += *at == SIZE_MAX ? 0 : *at > slot ? 2 : *at == slot ? 1 : 0;
    }
    t->shade_inner += 2;
    return LITRYN_OK;
}

/* A blurred shade in an ink no sRGB image holds (CMYK, Lab, a spot) or in a gradient: its image
 * becomes a mask (alpha) over a rectangle filled with the ink, so the PDF prints the ink through a
 * soft mask of the effect's alpha and SVG shows the ink's preview through the same alpha, which is
 * what the image of the preview showed. A gradient fills that rectangle, the effect's pixels' box,
 * which is its geometry: its angle and stops span the box as a filled shape's span its bounds, in
 * the coordinates the image stands in (page space, or the parent's, which at most moves). In page
 * space (`inverse` set) the whole is inside a scope back to the parent's coordinates. */
static litryn_result slot_inked(paint_stream *t, size_t slot, const litryn_publishing_shade *shade,
                                const litryn_affine *inverse)
{
    litryn_native_scene *s = t->s;
    const size_t wrap = inverse ? 1 : 0, added = 5 + 2 * wrap;
    size_t counted = 0;
    TRY(records(s, added, &counted));
    TRY(litryn_vector_reserve(&s->graphics, s->graphics.length + added));
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    memmove(all + slot + 1 + added, all + slot + 1, (end - slot - 1) * sizeof(*all));
    s->graphics.length = end + added;
    const litryn_text_svg_graphic image = all[slot];
    const litryn_text_svg_graphic base = {.page = image.page,
                                          .before_line = image.before_line,
                                          .figure = image.figure,
                                          .omitted = image.omitted};
    const unsigned mask = ++t->masks;
    size_t at = slot;
    if (wrap)
    {
        all[at] = base;
        all[at].op = LITRYN_TEXT_SVG_OPEN;
        all[at++].scope = (litryn_text_svg_scope){.matrix = *inverse, .opacity = LITRYN_AFFINE_ONE};
    }
    all[at] = base;
    all[at].op = LITRYN_TEXT_SVG_MASK_OPEN;
    all[at++].source = mask - 1; /* Its ordinal until the page's records are in order. */
    all[at++] = image;
    all[at] = base;
    all[at++].op = LITRYN_TEXT_SVG_MASK_CLOSE;
    all[at] = base;
    all[at].op = LITRYN_TEXT_SVG_OPEN;
    all[at++].scope = (litryn_text_svg_scope){.matrix = litryn_affine_identity(),
                                              .opacity = LITRYN_AFFINE_ONE,
                                              .mask = mask,
                                              .ink_group = true};
    litryn_text_svg_graphic fill = base;
    fill.op = LITRYN_TEXT_SVG_PAINT;
    fill.source = t->next_source++;
    fill.left = image.left;
    fill.top = image.top;
    fill.right = image.right;
    fill.bottom = image.bottom;
    memcpy(fill.rgb, shade->rgb, sizeof(fill.rgb));
    fill.ink = shade->ink;
    TRY(litryn_native_scene_record_gradient(t, &shade->gradient, &fill.gradient));
    all[at++] = fill;
    all[at] = base;
    all[at++].op = LITRYN_TEXT_SVG_CLOSE;
    if (wrap)
    {
        all[at] = base;
        all[at++].op = LITRYN_TEXT_SVG_CLOSE;
    }
    for (unsigned k = 0; k < t->open_count; ++k)
    {
        t->open[k] += t->open[k] > slot ? added : 0;
    }
    for (unsigned k = 0; k <= LITRYN_PUBLISHING_SHADES; ++k)
    {
        size_t *held = &t->shade_images[k];
        *held += *held == SIZE_MAX ? 0 : *held > slot ? added : *held == slot ? 1 + wrap : 0;
    }
    t->shade_inner += added;
    return LITRYN_OK;
}

/* A shaded group's effects, now that its content is painted: each one's pixels, kept by the
 * scene, into the image record open_group left for it. In its parent's coordinates (a shadow moved
 * by its offset, in page space since the parent at most moves), its bounds the graph's and, with a
 * frame's text, also where that text and the rest paint (items_bounds); or, drawn in page space
 * (shade_device), bounded by what it paints there, each image placed in page space through a scope
 * back to the parent's coordinates and a hard shade's offset taken back with it. Each effect's
 * pixels, and its page's, are within their limits or refused at the option (problem 3133), as is
 * content past the raster's edges. A blurred shade in CMYK, Lab or a spot prints its ink through a
 * mask of its pixels (slot_inked). Records move only once the raster is done, since its items
 * point into them. */
litryn_result litryn_native_scene_shade_paint(paint_stream *t, const litryn_publishing_node *node)
{
    litryn_native_scene *s = t->s;
    const litryn_publishing_effect *e = litryn_publishing_node_effect(t->model, node);
    if (t->shade_refused != LITRYN_PUBLISHING_HINT_NONE)
    {
        return litryn_native_scene_effect_refused(t, shade_at(e), t->shade_refused);
    }
    litryn_affine inverse = litryn_affine_identity();
    if (t->shade_device && litryn_affine_invert(&t->shade_map, &inverse) != LITRYN_OK)
    {
        return litryn_native_scene_effect_refused(t, shade_at(e),
                                                  LITRYN_PUBLISHING_HINT_EFFECT_PLACE);
    }
    litryn_vector items, boxes, key = {0}, copies = {0};
    shade_text text = {0};
    const bool hard =
        (e->shade[LITRYN_PUBLISHING_SHADOW].present && e->shade[LITRYN_PUBLISHING_SHADOW].hard) ||
        (e->shade[LITRYN_PUBLISHING_GLOW].present && e->shade[LITRYN_PUBLISHING_GLOW].hard);
    TRY(litryn_vector_init(&items, s->allocator, sizeof(litryn_effect_item),
                           _Alignof(litryn_effect_item)));
    litryn_result r = litryn_vector_init(&boxes, s->allocator, sizeof(litryn_path_segment),
                                         _Alignof(litryn_path_segment));
    r = r == LITRYN_OK ? litryn_vector_init(&key, s->allocator, 1, 1) : r;
    r = r == LITRYN_OK ? litryn_vector_init(&text.glyphs, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&text.decoded, s->allocator, sizeof(shade_pixels),
                                            _Alignof(shade_pixels))
                       : r;
    r = r == LITRYN_OK ? litryn_vector_init(&copies, s->allocator, sizeof(litryn_text_svg_graphic),
                                            _Alignof(litryn_text_svg_graphic))
                       : r;
    r = r == LITRYN_OK ? shade_items(t, e, &text, &items, &boxes) : r;
    /* A hard shade's copy of the text, made while the outlines are read. */
    r = r == LITRYN_OK && hard && text.from < text.to ? text_copies(t, &text, &copies) : r;
    int64_t bounds[4];
    memcpy(bounds, e->shade_bounds, sizeof(bounds));
    bool any = !t->shade_device && (bounds[0] || bounds[1] || bounds[2] || bounds[3]);
    if (r == LITRYN_OK && (e->shade_paint_bounds || t->shade_device))
    {
        int64_t ink[4];
        bool inked = false;
        r = items_bounds(&items, ink, &inked);
        const int64_t slack = LITRYN_AFFINE_ONE / 1200 + 1;
        for (size_t k = 0; r == LITRYN_OK && inked && k < 4; ++k)
        {
            const int64_t v = ink[k] + (k < 2 ? -slack : slack);
            bounds[k] = !any    ? v
                        : k < 2 ? (v < bounds[k] ? v : bounds[k])
                                : (v > bounds[k] ? v : bounds[k]);
        }
        any = any || inked;
    }
    for (unsigned which = 0; r == LITRYN_OK && which <= LITRYN_PUBLISHING_SHADES; ++which)
    {
        /* Shadow, glow, then a feather's mask: white, unmoved, at its own blur. */
        const bool feather = which == LITRYN_PUBLISHING_SHADES;
        const litryn_publishing_shade none = {.rgb = {255, 255, 255},
                                              .opacity_fixed = LITRYN_AFFINE_ONE,
                                              .blur_units = e->feather_units,
                                              .binding = e->feather_binding};
        const litryn_publishing_shade *shade = feather ? &none : &e->shade[which];
        if (t->shade_images[which] == SIZE_MAX || shade->hard || !any)
        {
            continue;
        }
        litryn_effect_grid grid;
        r = litryn_effect_plan(bounds, shade->blur_units, &grid);
        if (r == LITRYN_ERROR_LIMIT)
        {
            r = litryn_native_scene_effect_refused(t, shade->binding,
                                                   LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
            break;
        }
        r = r == LITRYN_OK ? litryn_vector_reserve(&s->effects, s->effects.length + 1) : r;
        effect_block *block = NULL;
        r = r == LITRYN_OK ? effect_pixels(s, &items, &grid, shade->rgb, shade->opacity_fixed,
                                           feather, &key, &block)
                           : r;
        if (r == LITRYN_ERROR_LIMIT && !s->limited)
        {
            /* The raster's arithmetic, not the document's memory (`limited`): a dash too short to
             * follow (LITRYN_EFFECT_CUTS), geometry beyond the grid's reach. */
            r = litryn_native_scene_effect_refused(t, shade->binding,
                                                   LITRYN_PUBLISHING_HINT_EFFECT_SIZE);
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        r = litryn_vector_append(&s->effects, &block, 1); /* Reserved: it cannot fail. */
        if (r != LITRYN_OK)
        {
            litryn_native_scene_block_release(block);
            break;
        }
        const litryn_effect_pixels px = block->pixels;
        int64_t box[4];
        litryn_text_svg_graphic *g =
            (litryn_text_svg_graphic *)s->graphics.data + t->shade_images[which];
        r = litryn_effect_place(&grid, box);
        memcpy(g->image.digest, block->digest, sizeof(block->digest));
        for (size_t k = 0; r == LITRYN_OK && k < 4; ++k)
        {
            box[k] += shade->offset_units[k % 2];
        }
        if (r != LITRYN_OK)
        {
            break;
        }
        g->left = g->image.clip[0] = g->image.image[0] = box[0];
        g->top = g->image.clip[1] = g->image.image[1] = box[1];
        g->right = g->image.clip[2] = g->image.image[2] = box[2];
        g->bottom = g->image.clip[3] = g->image.image[3] = box[3];
        /* Its PNG alone: a reader of pixels decodes them (pixels_acquire, shade_items). */
        g->image.encoded = px.png;
        g->image.bytes = px.png_bytes;
        g->image.rgba = NULL;
        g->image.pixel_bytes = 0;
        g->image.width = grid.width;
        g->image.height = grid.height;
        g->image.format = LITRYN_TEXT_SVG_PNG;
        g->image.interpolate = true;
    }
    litryn_vector_destroy(&items);
    litryn_vector_destroy(&boxes);
    litryn_vector_destroy(&key);
    shade_text_release(s, &text);
    /* Now records may move: the feather's slot, then the glow's, then the shadow's, so each lower
     * slot stays where it was. Hard shades are copies, the glow's first; one in page space moves by
     * its offset taken back into the parent's coordinates. */
    for (unsigned which = LITRYN_PUBLISHING_SHADES + 1; r == LITRYN_OK && which-- > 0;)
    {
        const bool feather = which == LITRYN_PUBLISHING_SHADES;
        const size_t slot = t->shade_images[which];
        if (slot == SIZE_MAX)
        {
            continue;
        }
        if (!feather && e->shade[which].hard)
        {
            litryn_publishing_shade moved = e->shade[which];
            if (t->shade_device)
            {
                const litryn_affine back = {inverse.a, inverse.b, inverse.c, inverse.d, 0, 0};
                r = litryn_affine_apply(&back, moved.offset_units[0], moved.offset_units[1],
                                        &moved.offset_units[0], &moved.offset_units[1]);
            }
            r = r == LITRYN_OK ? shade_vector(t, slot, &moved, &copies) : r;
        }
        else if (!any)
        {
            r = slot_empty(t, slot); /* Nothing painted (text with no ink): nothing to shade. */
        }
        else if (!feather && e->shade[which].device)
        {
            r = slot_inked(t, slot, &e->shade[which], t->shade_device ? &inverse : NULL);
        }
        else if (t->shade_device)
        {
            r = slot_wrap(t, slot, &inverse);
        }
    }
    litryn_vector_destroy(&copies);
    return r;
}
