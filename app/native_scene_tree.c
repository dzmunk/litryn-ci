/* The ordered page tree as paint: shapes, edges, paragraph boxes, rules, groups, artwork,
 * figures. */
#include "glyph_geometry.h"
#include "native_scene_internal.h"
#include "page_geometry.h"
#include "resource_digest.h"
#include "turn_map.h"
#include <stdlib.h>
#include <string.h>

#if LITRYN_NATIVE_RASTER

/* An image record's file: its owner's bytes and pixels, and for a PDF the page and box its row
 * shows and the last segment of the path it names (what the preview's box says). */
static void image_record(litryn_text_svg_image *out, const litryn_raster_view *resource,
                         const litryn_publishing_resource *row)
{
    out->encoded = resource->encoded;
    out->bytes = resource->image_bytes;
    out->rgba = resource->rgba;
    out->pixel_bytes = resource->bytes;
    out->width = resource->width;
    out->height = resource->height;
    out->format = resource->format == LITRYN_RASTER_JPEG   ? LITRYN_TEXT_SVG_JPEG
                  : resource->format == LITRYN_RASTER_PDF  ? LITRYN_TEXT_SVG_PDF
                  : resource->format == LITRYN_RASTER_SVG  ? LITRYN_TEXT_SVG_DRAWING
                  : resource->format == LITRYN_RASTER_TIFF ? LITRYN_TEXT_SVG_TIFF
                                                           : LITRYN_TEXT_SVG_PNG;
    out->preview = resource->preview;
    out->preview_bytes = resource->preview_bytes;
    out->opaque = resource->opaque;
    out->inverted = resource->inverted;
    out->components = resource->components;
    out->rgb = resource->format == LITRYN_RASTER_JPEG && resource->colour == LITRYN_JPEG_RGB;
    out->colour = resource->image_colour;
    memcpy(out->digest, resource->digest, sizeof(resource->digest));
    if (resource->format == LITRYN_RASTER_PDF)
    {
        out->pdf_page = row->pdf_page ? row->pdf_page : 1;
        out->pdf_box = row->pdf_box;
        const char *slash = strrchr(row->path, '/');
        const char *name = slash ? slash + 1 : row->path;
        size_t n = strlen(name);
        n = n < sizeof(out->name) ? n : sizeof(out->name) - 1;
        memcpy(out->name, name, n);
        out->name[n] = 0;
    }
}

/* All paints of a placed SVG share the one image's Figure. Its box is the placed
 * rectangle in page coordinates, even on a page with no text lines. */
static litryn_result page_picture(paint_stream *t, const litryn_publishing_image *g, size_t first)
{
    litryn_native_scene *s = t->s;
    const litryn_text_svg_graphic *paint =
        (const litryn_text_svg_graphic *)s->graphics.data + first;
    const litryn_affine *world = &t->model->nodes[g->node].world;
    const char *description = t->model->strings + g->alt;
    const char *owned = NULL;
    const size_t length = strlen(description);
    TRY(litryn_held_text_hold(&s->labels, description, length, &owned));
    litryn_text_svg_tag tag = {.role = LITRYN_TEXT_SVG_ROLE_FIGURE,
                               .parent = SIZE_MAX,
                               .alt = (const unsigned char *)owned,
                               .alt_length = length,
                               .boxed = true,
                               .page_box = true,
                               .line = t->page};
    for (size_t k = 0; k < 4; ++k)
    {
        litryn_layout_unit x;
        litryn_layout_unit y;
        TRY(litryn_affine_apply(world, k & 1 ? paint->right : paint->left,
                                k & 2 ? paint->bottom : paint->top, &x, &y));
        tag.box[0] = !k || x < tag.box[0] ? x : tag.box[0];
        tag.box[1] = !k || y < tag.box[1] ? y : tag.box[1];
        tag.box[2] = !k || x > tag.box[2] ? x : tag.box[2];
        tag.box[3] = !k || y > tag.box[3] ? y : tag.box[3];
    }
    TRY(litryn_vector_append(&s->page_pictures, &tag, 1));
    litryn_text_svg_graphic *records = s->graphics.data;
    for (size_t i = first; i < s->graphics.length; ++i)
    {
        if (records[i].op == LITRYN_TEXT_SVG_PAINT &&
            !(i == first && paint->image.format == LITRYN_TEXT_SVG_DRAWING))
        {
            records[i].page_picture = s->page_pictures.length;
        }
    }
    return LITRYN_OK;
}

static litryn_result paint_image(paint_stream *t, const litryn_publishing_image *g, size_t source)
{
    const litryn_publishing_view *model = t->model;
    litryn_raster_image *selected;
    litryn_raster_view resource = {0};
    TRY(litryn_native_scene_bank_image(t, g->digest, &selected, &resource));
    REQUIRE(g->resource < model->resource_count);
    litryn_publishing_image_box box;
    TRY(litryn_publishing_image_materialize(g, &model->resources[g->resource], &box));
    litryn_text_svg_graphic paint = {.source = source,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .left = box.frame[0],
                                     .top = box.frame[1],
                                     .right = box.frame[2],
                                     .bottom = box.frame[3]};
    image_record(&paint.image, &resource, &model->resources[g->resource]);
    memcpy(paint.image.clip, box.clip, sizeof(box.clip));
    memcpy(paint.image.image, box.image, sizeof(box.image));
    TRY(litryn_raster_image_retain(selected));
    const litryn_result retained = litryn_vector_append(&t->s->images, &selected, 1);
    if (retained != LITRYN_OK)
    {
        litryn_raster_image_destroy(selected);
        return retained;
    }
    /* A placed SVG: its place, then its drawing. */
    TRY(litryn_native_scene_stream_add(t, &paint));
    return resource.format == LITRYN_RASTER_SVG
               ? litryn_native_scene_paint_drawing(t, resource.drawing, box.clip, box.image, source,
                                                   g->declaration)
               : LITRYN_OK;
}
#endif

/* A stroke's line on its paint record (LANGUAGE §5): caps, joins, alignment and dashes, its dash
 * read in the stream's lists and materialized once (litryn_native_scene_hold_dash). */
static litryn_result line_style(paint_stream *t, const litryn_line_value *l,
                                litryn_text_svg_graphic *paint)
{
    paint->cap = l->cap;
    paint->join = l->join;
    paint->align = l->align;
    paint->dash = NULL;
    paint->dash_count = 0;
    if (!l->dash_count)
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length *dash = NULL;
    size_t n = 0;
    REQUIRE(litryn_stop_table_dash(t->stops, l->dash, &dash, &n) && n == l->dash_count);
    litryn_vector units;
    TRY(litryn_vector_init(&units, t->s->allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    litryn_result r = litryn_vector_reserve(&units, n);
    for (size_t k = 0; r == LITRYN_OK && k < n; ++k)
    {
        litryn_layout_unit length = 0;
        r = litryn_layout_from_length(dash[k], &length);
        r = r == LITRYN_OK && length <= 0 ? LITRYN_ERROR_INVALID_ARGUMENT : r;
        r = r == LITRYN_OK ? litryn_vector_append(&units, &length, 1) : r;
    }
    r = r == LITRYN_OK ? litryn_native_scene_hold_dash(t->s, units.data, units.length, paint) : r;
    litryn_vector_destroy(&units);
    return r;
}

/* Where an open outline starts or ends, and the way it goes on there, away from the outline: the
 * first point that differs from its end, read inward. False when every point is its end. */
static bool outline_end(const litryn_path_segment *s, size_t count, bool end, int64_t at[2],
                        int64_t away[2])
{
    static const size_t points[] = {1, 1, 2, 3, 0};
    if (!count)
    {
        return false;
    }
    if (!end)
    {
        at[0] = s[0].x[0];
        at[1] = s[0].y[0];
        for (size_t i = 1; i < count && s[i].verb != LITRYN_PATH_MOVE; ++i)
        {
            for (size_t k = 0; k < points[s[i].verb]; ++k)
            {
                if (s[i].x[k] != at[0] || s[i].y[k] != at[1])
                {
                    away[0] = at[0] - s[i].x[k];
                    away[1] = at[1] - s[i].y[k];
                    return true;
                }
            }
        }
        return false;
    }
    const litryn_path_segment *last = &s[count - 1];
    if (!points[last->verb])
    {
        return false;
    }
    at[0] = last->x[points[last->verb] - 1];
    at[1] = last->y[points[last->verb] - 1];
    for (size_t i = count; i-- > 0;)
    {
        for (size_t k = points[s[i].verb]; k-- > 0;)
        {
            if (s[i].x[k] != at[0] || s[i].y[k] != at[1])
            {
                away[0] = at[0] - s[i].x[k];
                away[1] = at[1] - s[i].y[k];
                return true;
            }
        }
        if (s[i].verb == LITRYN_PATH_MOVE)
        {
            break;
        }
    }
    return false;
}

/* An arrowhead (LANGUAGE §5), filled in its stroke's paint after it: one more record of the
 * same shape, its outline held relative to its own extent's corner. */
static litryn_result paint_head(paint_stream *t, const litryn_text_svg_graphic *stroke,
                                unsigned kind, const int64_t at[2], const int64_t away[2])
{
    litryn_path_segment s[6];
    size_t count = 0;
    TRY(litryn_path_head(kind, at[0], at[1], away[0], away[1], stroke->stroke, s, &count));
    int64_t extent[4];
    REQUIRE(litryn_path_bounds(s, count, extent));
    if (extent[0] >= extent[2] || extent[1] >= extent[3])
    {
        return LITRYN_OK; /* Too fine to paint. */
    }
    litryn_text_svg_graphic head = {.source = stroke->source,
                                    .page = stroke->page,
                                    .before_line = stroke->before_line,
                                    .left = extent[0],
                                    .top = extent[1],
                                    .right = extent[2],
                                    .bottom = extent[3],
                                    .outline_count = count,
                                    .head = true};
    memcpy(head.rgb, stroke->rgb, sizeof(head.rgb));
    head.ink = stroke->ink;
    head.overprint = stroke->overprint;
    head.gradient = stroke->gradient;
    if (head.gradient.count)
    {
        /* Its stroke's gradient, the same span, relative to its own corner. */
        const int64_t dx = stroke->left - head.left;
        const int64_t dy = stroke->top - head.top;
        head.gradient.geometry[0] += dx;
        head.gradient.geometry[1] += dy;
        if (!head.gradient.radial)
        {
            head.gradient.geometry[2] += dx;
            head.gradient.geometry[3] += dy;
        }
    }
    static const size_t points[] = {1, 1, 2, 3, 0};
    for (size_t i = 0; i < count; ++i)
    {
        head.outline[i] = (litryn_path_segment){.verb = s[i].verb};
        for (size_t k = 0; k < points[s[i].verb]; ++k)
        {
            head.outline[i].x[k] = s[i].x[k] - extent[0];
            head.outline[i].y[k] = s[i].y[k] - extent[1];
        }
    }
    return litryn_native_scene_stream_add(t, &head);
}

/* A stroke's record, beneath its shape's fill when its `line` is aligned outside it (where it
 * never meets the fill, and a fill covers any part of an outline drawn over itself), else over
 * it; then its arrowheads. */
static litryn_result paint_stroke(paint_stream *t, const litryn_line_value *line,
                                  const litryn_text_svg_graphic *fill, bool filled,
                                  const litryn_text_svg_graphic *stroke)
{
    if (filled && line->align == LITRYN_LINE_ALIGN_OUTSIDE)
    {
        TRY(litryn_native_scene_stream_add(t, stroke));
        return litryn_native_scene_stream_add(t, fill);
    }
    if (filled)
    {
        TRY(litryn_native_scene_stream_add(t, fill));
    }
    return litryn_native_scene_stream_add(t, stroke);
}

static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_publishing_part_view *parts, size_t source,
                                 const litryn_publishing_stroke_edges *edges);

/* Whether two edges' strokes paint alike: paint, width, line and alignment. */
static bool edges_alike(const litryn_text_svg_graphic *a, const litryn_text_svg_graphic *b,
                        const litryn_line_value *la, const litryn_line_value *lb)
{
    if (a->stroke != b->stroke || memcmp(a->rgb, b->rgb, sizeof(a->rgb)) ||
        !litryn_ink_equal(&a->ink, &b->ink) || a->cap != b->cap || a->join != b->join ||
        la->align != lb->align || a->dash_count != b->dash_count ||
        !litryn_gradient_equal(&la->gradient, &lb->gradient))
    {
        return false;
    }
    for (size_t k = 0; k < a->dash_count; ++k)
    {
        if (a->dash[k] != b->dash[k])
        {
            return false;
        }
    }
    return true;
}

/* Corner `c` (0 top-left, clockwise) of a box `width` by `height` at the origin, rounded by
 * `radius`, on an edge's line `shift` into the box (LANGUAGE §5): the arc about the corner's
 * centre whose radius is the corner's less the shift. *arc false when that radius is not positive:
 * the line meets the corner's diagonal at `at`. Else `at` is where the arc starts, clockwise,
 * `whole` is the arc and `halves` it split at the diagonal (litryn_path_corner_arc). */
static litryn_result edge_corner(litryn_layout_unit width, litryn_layout_unit height,
                                 litryn_layout_unit radius, size_t c, litryn_layout_unit shift,
                                 bool *arc, litryn_layout_unit at[2], litryn_path_segment *whole,
                                 litryn_path_segment halves[2])
{
    static const int inward[4][2] = {{1, 1}, {-1, 1}, {-1, -1}, {1, -1}};
    static const int start[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};
    const litryn_layout_unit corner[2] = {c == 1 || c == 2 ? width : 0, c >= 2 ? height : 0};
    const litryn_layout_unit on = radius - shift;
    *arc = on > 0;
    if (!*arc)
    {
        at[0] = corner[0] + shift * inward[c][0];
        at[1] = corner[1] + shift * inward[c][1];
        return LITRYN_OK;
    }
    const litryn_layout_unit centre[2] = {corner[0] + radius * inward[c][0],
                                          corner[1] + radius * inward[c][1]};
    at[0] = centre[0] + on * start[c][0];
    at[1] = centre[1] + on * start[c][1];
    TRY(litryn_path_corner_arc(centre[0], centre[1], on, (unsigned)c, false, whole));
    return litryn_path_corner_arc(centre[0], centre[1], on, (unsigned)c, true, halves);
}

/* Append to a run a line to x, y, unless its pen is there. */
static litryn_result run_line(litryn_text_svg_graphic *run, litryn_layout_unit x,
                              litryn_layout_unit y)
{
    const litryn_path_segment *last = &run->outline[run->outline_count - 1];
    const size_t end = last->verb == LITRYN_PATH_CUBIC ? 2 : 0;
    if (last->x[end] == x && last->y[end] == y)
    {
        return LITRYN_OK;
    }
    REQUIRE(run->outline_count < LITRYN_TEXT_SVG_OUTLINE);
    run->outline[run->outline_count++] =
        (litryn_path_segment){.verb = LITRYN_PATH_LINE, .x = {x}, .y = {y}};
    return LITRYN_OK;
}

static litryn_result run_curve(litryn_text_svg_graphic *run, const litryn_path_segment *curve)
{
    REQUIRE(run->outline_count < LITRYN_TEXT_SVG_OUTLINE);
    run->outline[run->outline_count++] = *curve;
    return LITRYN_OK;
}

/* An edge's gradient (LANGUAGE §5): it spans what its line stroking the whole of `outer` (left,
 * top, right, bottom: the box, or a table rule's table) would, outer grown by half its width
 * centred, its width aligned outside and nothing inside, placed relative to the record's corner, so
 * four edges alike paint exactly as that whole stroke. */
static litryn_result edge_gradient(paint_stream *t, const litryn_line_value *l,
                                   litryn_layout_unit width, const litryn_layout_unit outer[4],
                                   const litryn_text_svg_graphic *paint,
                                   litryn_text_svg_gradient *out)
{
    *out = (litryn_text_svg_gradient){0};
    TRY(litryn_native_scene_record_gradient(t, &l->gradient, out));
    if (!out->count)
    {
        return LITRYN_OK;
    }
    const int64_t grow = l->align == LITRYN_LINE_ALIGN_INSIDE    ? 0
                         : l->align == LITRYN_LINE_ALIGN_OUTSIDE ? width
                                                                 : width / 2;
    const int64_t box[4] = {outer[0] - grow, outer[1] - grow, outer[2] + grow, outer[3] + grow};
    litryn_text_svg_gradient_span(out, box, paint->left, paint->top);
    return LITRYN_OK;
}

/* A box stroked by edge (LANGUAGE §5, §12), its fill `paint` first. Its edges, clockwise from
 * the top, are drawn in runs: each the longest stretch of neighbouring edges whose strokes paint
 * alike, one open outline along the edges' own lines (each aligned by moving it half its width),
 * meeting at their corners with the run's join, its free ends taking its cap; runs are painted in
 * the order of their first edges. At a rounded corner an edge's line runs on along the corner's
 * arc, about its centre, its radius less the line's shift into the box: a run turns the whole
 * arc, and a run's end stops at the arc's middle, on the corner's diagonal, so two runs meet
 * there; where that radius is not positive the line meets the diagonal instead, as a square
 * corner's lines meet. Four edges alike are the box stroked by that one line, painted exactly as
 * it is. */
static litryn_result paint_edges(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_publishing_part_view *parts,
                                 const litryn_text_svg_graphic *paint, bool filled,
                                 const litryn_publishing_graphic_box *box,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_publishing_edge_box at;
    TRY(litryn_publishing_edges_materialize(g, edges, &at));
    /* What a gradient edge spans: its box, or the table a rule belongs to (t->edge_span). */
    const litryn_layout_unit own[4] = {box->left, box->top, box->right, box->bottom};
    const litryn_layout_unit *outer = t->edge_span ? t->edge_span : own;
    litryn_text_svg_graphic stroke[4];
    for (size_t k = 0; k < 4; ++k)
    {
        const litryn_line_value *l = &edges->edge[k].line;
        stroke[k] = *paint;
        stroke[k].outlined = true;
        stroke[k].stroke = at.stroke[k];
        stroke[k].rgb[0] = l->rgb >> 16 & 0xffu;
        stroke[k].rgb[1] = l->rgb >> 8 & 0xffu;
        stroke[k].rgb[2] = l->rgb & 0xffu;
        stroke[k].ink = l->ink;
        stroke[k].overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
        TRY(edge_gradient(t, l, at.stroke[k], outer, paint, &stroke[k].gradient));
        stroke[k].outline_count = 0;
        TRY(line_style(t, l, &stroke[k]));
        stroke[k].align = 0; /* Its line is moved instead. */
    }
    bool alike[4]; /* alike[k]: edge k and the next both paint, alike. */
    for (size_t k = 0; k < 4; ++k)
    {
        const size_t next = (k + 1) % 4;
        alike[k] =
            (at.painted >> k & 1u) && (at.painted >> next & 1u) &&
            edges_alike(&stroke[k], &stroke[next], &edges->edge[k].line, &edges->edge[next].line);
    }
    if (alike[0] && alike[1] && alike[2] && alike[3])
    {
        litryn_publishing_graphic whole = *g;
        whole.edges = 0;
        const litryn_publishing_line_part line = {.line = edges->edge[0].line};
        const litryn_publishing_gradients gradients = {.fill = parts->gradients->fill,
                                                       .stroke = edges->edge[0].line.gradient};
        const litryn_publishing_part_view whole_parts = {
            .gradients = &gradients, .line = &line, .corner = parts->corner};
        whole.lengths[4] = edges->edge[0].line.width;
        memcpy(whole.stroke_rgb, stroke[0].rgb, sizeof(whole.stroke_rgb));
        whole.stroke_ink = stroke[0].ink;
        return paint_shape(t, &whole, &whole_parts, paint->source, NULL);
    }
    if (filled)
    {
        TRY(litryn_native_scene_stream_add(t, paint));
    }
    /* Where each edge starts and ends, and the corner after it, on the edges' own lines. */
    const litryn_layout_unit l = box->left;
    const litryn_layout_unit r = box->right;
    const litryn_layout_unit top = box->top;
    const litryn_layout_unit b = box->bottom;
    const litryn_layout_unit starts[4][2] = {
        {l, at.at[0]}, {at.at[1], top}, {r, at.at[2]}, {at.at[3], b}};
    const litryn_layout_unit ends[4][2] = {
        {r, at.at[0]}, {at.at[1], b}, {l, at.at[2]}, {at.at[3], top}};
    const litryn_layout_unit corners[4][2] = {
        {at.at[1], at.at[0]}, {at.at[1], at.at[2]}, {at.at[3], at.at[2]}, {at.at[3], at.at[0]}};
    /* Each edge's line's shift into the box (negative: out of it). */
    const litryn_layout_unit shift[4] = {at.at[0] - top, r - at.at[1], b - at.at[2], at.at[3] - l};
    for (size_t first = 0; first < 4; ++first)
    {
        if (!(at.painted >> first & 1u) || alike[(first + 3) % 4])
        {
            continue; /* Paints nothing, or continues the run before it. */
        }
        litryn_text_svg_graphic run = stroke[first];
        size_t k = first;
        bool arc = false;
        litryn_layout_unit point[2];
        litryn_path_segment whole;
        litryn_path_segment halves[2] = {0};
        if (box->corner[k])
        {
            /* From the corner before it: the second half of its arc, or its diagonal. */
            TRY(edge_corner(r - l, b - top, box->corner[k], k, shift[k], &arc, point, &whole,
                            halves));
            run.outline[run.outline_count++] =
                (litryn_path_segment){.verb = LITRYN_PATH_MOVE,
                                      .x = {arc ? halves[0].x[2] : point[0]},
                                      .y = {arc ? halves[0].y[2] : point[1]}};
            if (arc)
            {
                TRY(run_curve(&run, &halves[1]));
            }
        }
        else
        {
            run.outline[run.outline_count++] = (litryn_path_segment){
                .verb = LITRYN_PATH_MOVE, .x = {starts[k][0] - l}, .y = {starts[k][1] - top}};
        }
        for (;; k = (k + 1) % 4)
        {
            const size_t c = (k + 1) % 4;
            if (!box->corner[c])
            {
                const litryn_layout_unit *to = alike[k] ? corners[k] : ends[k];
                TRY(run_line(&run, to[0] - l, to[1] - top));
            }
            else
            {
                TRY(edge_corner(r - l, b - top, box->corner[c], c, shift[k], &arc, point, &whole,
                                halves));
                TRY(run_line(&run, point[0], point[1]));
                if (arc)
                {
                    TRY(run_curve(&run, alike[k] ? &whole : &halves[0]));
                }
            }
            if (!alike[k])
            {
                break;
            }
        }
        TRY(litryn_native_scene_stream_add(t, &run));
    }
    return LITRYN_OK;
}

/* A stroke's gradient (LANGUAGE §5), exact as the graph resolved it, spanning the box its line
 * paints (litryn_text_svg_stroke_span). */
static litryn_result stroke_gradient(paint_stream *t, const litryn_gradient *g,
                                     litryn_text_svg_graphic *stroke)
{
    stroke->gradient = (litryn_text_svg_gradient){0};
    TRY(litryn_native_scene_record_gradient(t, g, &stroke->gradient));
    litryn_text_svg_stroke_span(stroke);
    return LITRYN_OK;
}

/* A shape's fill: its colour, or a gradient exact as the graph resolved it. */
static litryn_result fill_paint(paint_stream *t, const litryn_publishing_graphic *g,
                                const litryn_publishing_part_view *parts,
                                litryn_text_svg_graphic *paint)
{
    memcpy(paint->rgb, g->rgb, sizeof(paint->rgb));
    paint->ink = g->ink;
    /* A line's paint is its stroke. */
    paint->overprint =
        (g->overprint & (g->kind == LITRYN_PUBLISHING_LINE ? LITRYN_PUBLISHING_STROKED
                                                           : LITRYN_PUBLISHING_FILLED)) != 0;
    return litryn_native_scene_record_gradient(t, &parts->gradients->fill, &paint->gradient);
}

/* A shape with its `parts`, `edges` its stroke's edges when written by edge (NULL: none, or the
 * graph's row). */
static litryn_result paint_shape(paint_stream *t, const litryn_publishing_graphic *g,
                                 const litryn_publishing_part_view *parts, size_t source,
                                 const litryn_publishing_stroke_edges *edges)
{
    litryn_text_svg_graphic paint = {.source = source, .page = t->page, .before_line = t->before};
    TRY(fill_paint(t, g, parts, &paint));
    const bool path = g->kind == LITRYN_PUBLISHING_PATH;
    if (g->shape != SIZE_MAX || path)
    {
        /* A path's own segments or a declared shape's outline, both relative to x, y. */
        const litryn_publishing_shape *shape = path ? NULL : &t->model->shapes[g->shape];
        const size_t first = path ? g->segments : shape->segments;
        const size_t count = path ? g->segment_count : shape->segment_count;
        if (!count || !(g->paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)))
        {
            return LITRYN_OK; /* A boolean with an empty result, or no paint, paints nothing. */
        }
        /* Its origin, and its stroke's width, materialized as a box's corner and stroke are. */
        litryn_publishing_graphic_box origin;
        litryn_publishing_graphic placed = *g;
        placed.shape = SIZE_MAX;
        placed.kind = LITRYN_PUBLISHING_RECTANGLE;
        placed.paints = g->paints & LITRYN_PUBLISHING_STROKED;
        placed.segment_count = 0;
        const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
        placed.lengths[2] = placed.lengths[3] = one;
        TRY(litryn_publishing_graphic_materialize(&placed, &parts->corner->corner, &origin));
        litryn_layout_unit extent[4];
        paint.path = t->paths + first;
        paint.path_count = count;
        REQUIRE(litryn_path_bounds(paint.path, paint.path_count, extent));
        paint.left = origin.left;
        paint.top = origin.top;
        paint.right = origin.left + extent[2];
        paint.bottom = origin.top + extent[3];
        const bool filled = g->paints & LITRYN_PUBLISHING_FILLED;
        if (!(g->paints & LITRYN_PUBLISHING_STROKED))
        {
            return filled ? litryn_native_scene_stream_add(t, &paint) : LITRYN_OK;
        }
        /* A path's stroke is one more record of the same outline, open outlines left open. */
        litryn_text_svg_graphic stroke = paint;
        stroke.outlined = true;
        stroke.stroke = origin.stroke;
        memcpy(stroke.rgb, g->stroke_rgb, sizeof(stroke.rgb));
        stroke.ink = g->stroke_ink;
        stroke.overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
        TRY(line_style(t, &parts->line->line, &stroke));
        TRY(stroke_gradient(t, &parts->gradients->stroke, &stroke));
        TRY(paint_stroke(t, &parts->line->line, &paint, filled, &stroke));
        for (size_t end = 0; end < 2; ++end)
        {
            const unsigned kind = end ? parts->line->line.end : parts->line->line.start;
            int64_t at[2];
            int64_t away[2];
            if (kind && outline_end(paint.path, paint.path_count, end, at, away))
            {
                at[0] += origin.left;
                at[1] += origin.top;
                TRY(paint_head(t, &stroke, kind, at, away));
            }
        }
        return LITRYN_OK;
    }
    litryn_publishing_graphic_box box;
    TRY(litryn_publishing_graphic_materialize(g, &parts->corner->corner, &box));
    paint.left = box.left;
    paint.top = box.top;
    paint.right = box.right;
    paint.bottom = box.bottom;
    if (g->kind == LITRYN_PUBLISHING_LINE)
    {
        paint.line = true;
        paint.stroke = box.stroke;
        if (!(g->paints & LITRYN_PUBLISHING_STROKED))
        {
            return LITRYN_OK;
        }
        TRY(line_style(t, &parts->line->line, &paint));
        TRY(stroke_gradient(t, &parts->gradients->fill, &paint));
        TRY(litryn_native_scene_stream_add(t, &paint));
        /* Its arrowheads, at its start and its end, pointing away from it. */
        const int64_t start[2] = {box.left, box.top};
        const int64_t end[2] = {box.right, box.bottom};
        const int64_t back[2] = {box.left - box.right, box.top - box.bottom};
        const int64_t on[2] = {box.right - box.left, box.bottom - box.top};
        if (parts->line->line.start)
        {
            TRY(paint_head(t, &paint, parts->line->line.start, start, back));
        }
        return parts->line->line.end ? paint_head(t, &paint, parts->line->line.end, end, on)
                                     : LITRYN_OK;
    }
    /* An ellipse is its own outline, inscribed in its box; a rectangle's stroke follows its
     * edges. Both are held relative to the box's corner, which the writer adds back. */
    const bool ellipse = g->kind == LITRYN_PUBLISHING_ELLIPSE;
    if (ellipse)
    {
        TRY(litryn_path_ellipse_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                         paint.outline));
        paint.outline_count = 6;
    }
    /* A rectangle with a rounded corner is its own outline too (LANGUAGE §5); with none it
     * stays the plain rectangle. */
    const bool rounded =
        !ellipse && (box.corner[0] || box.corner[1] || box.corner[2] || box.corner[3]);
    if (rounded)
    {
        TRY(litryn_path_rounded_rectangle_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                                   box.corner, paint.outline,
                                                   &paint.outline_count));
    }
    const bool filled = g->paints & LITRYN_PUBLISHING_FILLED;
    if (g->edges)
    {
        REQUIRE(!ellipse);
        REQUIRE(edges || g->edges <= t->model->box_edge_count);
        return paint_edges(t, g, parts, &paint, filled, &box,
                           edges ? edges : &t->model->box_edges[g->edges - 1]);
    }
    if (!(g->paints & LITRYN_PUBLISHING_STROKED))
    {
        return filled ? litryn_native_scene_stream_add(t, &paint) : LITRYN_OK;
    }
    /* Its stroke, one more record of the same shape. */
    litryn_text_svg_graphic stroke = paint;
    stroke.outlined = true;
    stroke.stroke = box.stroke;
    memcpy(stroke.rgb, g->stroke_rgb, sizeof(stroke.rgb));
    stroke.ink = g->stroke_ink;
    stroke.overprint = (g->overprint & LITRYN_PUBLISHING_STROKED) != 0;
    if (!ellipse && !rounded)
    {
        TRY(litryn_path_rectangle_segments(0, 0, box.right - box.left, box.bottom - box.top,
                                           stroke.outline));
        stroke.outline_count = 5;
    }
    TRY(line_style(t, &parts->line->line, &stroke));
    TRY(stroke_gradient(t, &parts->gradients->stroke, &stroke));
    return paint_stroke(t, &parts->line->line, &paint, filled, &stroke);
}

/* A graphic of the graph (a drawn shape or a frame's paint), its parts its rows. */
static litryn_result paint_graphic(paint_stream *t, const litryn_publishing_graphic *g,
                                   size_t source)
{
    const litryn_publishing_part_view parts = litryn_publishing_graphic_parts(t->model, g);
    return paint_shape(t, g, &parts, source, NULL);
}

/* A frame's own paint (LANGUAGE §5): its fill and stroke as a rectangle of its box `lengths`
 * (x, y, width, height), with its corners, painted before its text as one more source. */
static litryn_result paint_frame_box(paint_stream *t, size_t paint_box,
                                     const litryn_quantity_length lengths[4])
{
    if (!paint_box)
    {
        return LITRYN_OK;
    }
    REQUIRE(paint_box <= t->model->frame_paint_count);
    litryn_publishing_graphic local = t->model->frame_paints[paint_box - 1];
    if (!(local.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)))
    {
        return LITRYN_OK; /* Only rounded corners: nothing to paint. */
    }
    memcpy(local.lengths, lengths, 4 * sizeof(*lengths));
    return paint_graphic(t, &local, t->next_source++);
}

/* Exactly `u` Q31.32 inches, as a length in lowest terms. */
static litryn_quantity_length unit_length(litryn_layout_unit u)
{
    litryn_u64 n = u < 0 ? (litryn_u64)0 - (litryn_u64)u : (litryn_u64)u;
    litryn_u64 d = (litryn_u64)LITRYN_LAYOUT_ONE_INCH;
    while (n && !(n & 1u) && d > 1)
    {
        n >>= 1;
        d >>= 1;
    }
    return (litryn_quantity_length){.absolute = {n, n ? d : 1, u < 0}, .em = {0, 1, false}};
}

/* A frame length in layout units: zero, or its magnitude's materialized, signed. */
litryn_result litryn_native_scene_frame_unit(litryn_quantity_length v, litryn_layout_unit *out)
{
    if (!v.absolute.numerator)
    {
        *out = 0;
        return LITRYN_OK;
    }
    litryn_quantity_length magnitude = v;
    magnitude.absolute.negative = false;
    TRY(litryn_layout_from_length(magnitude, out));
    REQUIRE(*out < (INT64_C(1) << 50));
    *out = v.absolute.negative ? -*out : *out;
    return LITRYN_OK;
}

/* The column of display line `local` that a paragraph box spans, where layout placed it: a nudged
 * line's box stands moved with it (litryn_glyph_geometry_line.nudge), its box does not. */
static litryn_line_box box_column(const litryn_text_display_view *d, size_t local)
{
    const size_t page = litryn_text_display_line_page(d, local);
    if (d->lanes)
    {
        return litryn_text_display_page_box(d, page, local, true);
    }
    litryn_line_box box = litryn_text_display_page_box(d, page, local, false);
    const litryn_layout_unit *nudge = litryn_text_display_page_placed(d, page, local)->nudge;
    box.left -= nudge[0];
    box.right -= nudge[0];
    box.top -= nudge[1];
    box.bottom -= nudge[1];
    return box;
}

/* One band of a frame's columns' rules (paint_frame_rules): in each gutter whose two columns
 * (bits of `held`) hold a line, a line down its middle from `top` to `foot`. */
static litryn_result paint_band_rules(paint_stream *t, litryn_publishing_frame_view holder,
                                      litryn_layout_unit left, litryn_layout_unit column,
                                      litryn_layout_unit gutter, unsigned held,
                                      litryn_layout_unit top, litryn_layout_unit foot)
{
    if (foot <= top)
    {
        return LITRYN_OK;
    }
    for (litryn_layout_unit k = 1; k < (litryn_layout_unit)holder.definition->columns; ++k)
    {
        if ((held >> (k - 1) & 3u) != 3u)
        {
            continue; /* A column holding no line in the band has no rule beside it. */
        }
        litryn_publishing_graphic rule = t->model->frame_paints[holder.rule_box - 1];
        rule.lengths[0] = unit_length(left + k * column + (k - 1) * gutter + gutter / 2);
        rule.lengths[1] = unit_length(top);
        rule.lengths[2] = unit_length(0);
        rule.lengths[3] = unit_length(foot - top);
        TRY(paint_graphic(t, &rule, t->next_source++));
    }
    return LITRYN_OK;
}

/* A frame's column rules (LANGUAGE §5): in each band of its columns on this page, in each gutter
 * between two columns that hold a line of the band, a line down the gutter's middle from the
 * band's top to its last line's foot, in the frame's coordinates, as a \line with the rule's
 * stroke, each a paint source no object owns. A span band has none and ends the band above it.
 * The frame's lines are the scene's from `before` on at this frame, in thread order (each band
 * from the top down, a band of columns column by column, its notes after the thread's columns,
 * standing with the band they follow). Gutter k's middle is the inset box's left plus k column
 * widths and k - 1/2 gutters, the column width (inner width less the gutters, over the columns)
 * taken once in layout units, floored; a line's column is the one nearest its column box's left,
 * and a column box wider than one and a half columns is a span band's. */
static litryn_result paint_frame_rules(paint_stream *t, litryn_publishing_frame_view holder)
{
    if (!holder.rule_box || holder.definition->columns < 2 || holder.definition->shaped ||
        holder.definition->along)
    {
        return LITRYN_OK;
    }
    REQUIRE(holder.rule_box <= t->model->frame_paint_count && holder.definition->columns);
    litryn_layout_unit v[LITRYN_PUBLISHING_FRAME_LENGTHS];
    for (size_t k = 0; k < LITRYN_PUBLISHING_FRAME_LENGTHS; ++k)
    {
        TRY(litryn_native_scene_frame_unit(holder.definition->lengths[k], &v[k]));
    }
    const litryn_layout_unit inset = v[LITRYN_PUBLISHING_INSET];
    const litryn_layout_unit gutter = v[LITRYN_PUBLISHING_GUTTER];
    const litryn_layout_unit left = v[LITRYN_PUBLISHING_X] + inset;
    const litryn_layout_unit width = v[LITRYN_PUBLISHING_WIDTH] - 2 * inset;
    const litryn_layout_unit columns = (litryn_layout_unit)holder.definition->columns;
    const litryn_layout_unit spread = width - (columns - 1) * gutter;
    if (spread <= 0 || v[LITRYN_PUBLISHING_HEIGHT] - 2 * inset <= 0)
    {
        return LITRYN_OK; /* No room for columns: no gutters to rule. */
    }
    const litryn_layout_unit column = spread / columns;
    litryn_native_scene *s = t->s;
    const litryn_native_scene_run *runs = s->runs.data;
    const child *children = s->children.data;
    unsigned held = 0;
    litryn_layout_unit top = 0;
    litryn_layout_unit foot = 0;
    for (size_t k = t->run;
         k < s->runs.length && runs[k].page == holder.page && runs[k].paint == holder.paint; ++k)
    {
        const litryn_text_display_view *d = &children[runs[k].owner.story].display;
        const size_t page = litryn_text_display_line_page(d, runs[k].owner.local);
        if (litryn_publishing_frame_at(t->model->order, runs[k].frame).definition !=
            holder.definition)
        {
            continue;
        }
        for (size_t local = runs[k].owner.local; local < runs[k].owner.local + runs[k].count;
             ++local)
        {
            TRY(charge(s, 1));
            const litryn_line_box box = box_column(d, local);
            if (2 * (box.right - box.left) > 3 * column)
            {
                TRY(paint_band_rules(t, holder, left, column, gutter, held, top, foot));
                held = 0; /* A span band: the band of columns above it ends. */
                continue;
            }
            const litryn_layout_unit pitch = column + gutter;
            litryn_layout_unit index = pitch > 0 ? (box.left - left + pitch / 2) / pitch : 0;
            index = index < 0 ? 0 : index >= columns ? columns - 1 : index;
            const litryn_glyph_geometry_line *line =
                litryn_text_display_page_placed(d, page, local);
            const litryn_layout_unit line_foot = line->block_end - line->nudge[1] + line->rest;
            if (!held)
            {
                top = box.top;
                foot = line_foot;
            }
            top = box.top < top ? box.top : top;
            foot = line_foot > foot ? line_foot : foot;
            held |= 1u << index;
        }
    }
    return paint_band_rules(t, holder, left, column, gutter, held, top, foot);
}

/* Whether two lines lie in one column: its box, page and frame (not their order). */
static bool same_column(litryn_line_box a, litryn_line_box b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
           a.page == b.page && a.frame == b.frame;
}

/* One part of a paragraph box (LANGUAGE §6), `rect` its left, top, right and bottom. A box
 * broken across columns, frames or pages is open where it breaks (`open_top`, `open_bottom`): no
 * edge is drawn there and its corners there are square. A part that breaks nowhere is the box
 * painted as a frame's is. */
static litryn_result paint_box_part(paint_stream *t, const litryn_paragraph_box *box,
                                    const litryn_layout_unit rect[4], bool open_top,
                                    bool open_bottom)
{
    if (!(box->paint.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)) ||
        rect[0] >= rect[2] || rect[1] >= rect[3])
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = box->paint;
    /* Its corner, square where it breaks. */
    litryn_publishing_corner_part corner = box->parts.corner;
    litryn_publishing_part_view parts = litryn_publishing_parts_read(&box->parts);
    parts.corner = &corner;
    g.lengths[0] = unit_length(rect[0]);
    g.lengths[1] = unit_length(rect[1]);
    g.lengths[2] = unit_length(rect[2] - rect[0]);
    g.lengths[3] = unit_length(rect[3] - rect[1]);
    g.edges = box->edged ? 1 : 0;
    const size_t source = t->next_source++;
    if (!open_top && !open_bottom)
    {
        return paint_shape(t, &g, &parts, source, box->edged ? &box->edges : NULL);
    }
    for (size_t k = 0; k < 4; ++k)
    {
        if ((k < 2 && open_top) || (k >= 2 && open_bottom))
        {
            corner.corner.radius[k] = zero;
        }
    }
    bool rounded = false;
    for (size_t k = 0; k < 4; ++k)
    {
        rounded |= corner.corner.radius[k].absolute.numerator != 0;
    }
    if (box->edged || !rounded || !(g.paints & LITRYN_PUBLISHING_STROKED) || t->bend)
    {
        /* Its edges, the one line a stroke of one line is on each, less those where it breaks,
         * rounded where it closes (on a path always, so its gradient spans the whole box bent,
         * box_bend.bounds). */
        litryn_publishing_stroke_edges edges = {0};
        if (box->edged)
        {
            edges = box->edges;
        }
        else if (g.paints & LITRYN_PUBLISHING_STROKED)
        {
            litryn_publishing_stroke_edge one = {.line = parts.line->line};
            one.line.painted = true;
            one.line.rgb =
                (litryn_u32)(g.stroke_rgb[0] << 16 | g.stroke_rgb[1] << 8 | g.stroke_rgb[2]);
            one.line.ink = g.stroke_ink;
            one.line.gradient = parts.gradients->stroke;
            one.line.width = g.lengths[4];
            edges = (litryn_publishing_stroke_edges){.written = 0xf, .edge = {one, one, one, one}};
        }
        edges.written &= (unsigned char)~((open_top ? 1u : 0u) | (open_bottom ? 4u : 0u));
        bool stroked = false;
        for (size_t k = 0; k < 4; ++k)
        {
            stroked |= ((unsigned)edges.written >> k & 1u) && edges.edge[k].line.painted;
        }
        g.paints = (unsigned char)((g.paints & LITRYN_PUBLISHING_FILLED) |
                                   (stroked ? LITRYN_PUBLISHING_STROKED : 0u));
        g.edges = stroked ? 1 : 0;
        return g.paints ? paint_shape(t, &g, &parts, source, stroked ? &edges : NULL) : LITRYN_OK;
    }
    /* Rounded and stroked by one line, broken on one side: its fill rounded where it closes, its
     * stroke the outline open where it breaks, aligned against the part it closes. */
    litryn_publishing_graphic_box at;
    TRY(litryn_publishing_graphic_materialize(&g, &corner.corner, &at));
    litryn_text_svg_graphic fill = {.source = source,
                                    .page = t->page,
                                    .before_line = t->before,
                                    .left = at.left,
                                    .top = at.top,
                                    .right = at.right,
                                    .bottom = at.bottom};
    TRY(fill_paint(t, &g, &parts, &fill));
    TRY(litryn_path_rounded_rectangle_segments(0, 0, at.right - at.left, at.bottom - at.top,
                                               at.corner, fill.outline, &fill.outline_count));
    litryn_text_svg_graphic stroke = fill;
    stroke.outlined = true;
    stroke.stroke = at.stroke;
    memcpy(stroke.rgb, g.stroke_rgb, sizeof(stroke.rgb));
    stroke.ink = g.stroke_ink;
    TRY(litryn_path_rounded_open_segments(0, 0, at.right - at.left, at.bottom - at.top, at.corner,
                                          open_top, stroke.outline, &stroke.outline_count));
    TRY(line_style(t, &parts.line->line, &stroke));
    TRY(stroke_gradient(t, &parts.gradients->stroke, &stroke));
    return paint_stroke(t, &parts.line->line, &fill, (g.paints & LITRYN_PUBLISHING_FILLED) != 0,
                        &stroke);
}

/* A paragraph box on a line bent onto a path (LANGUAGE §5, §6): the part `rect` of the line unbent,
 * from its run's first line's top to its last line's bottom widened by its insets, across its
 * column or its text, painted as on an upright line and each record bent onto the frame's path as
 * the line's glyphs are (bend_add): a ribbon of the line's depth along the path, its corners at its
 * two ends, its top and bottom edges the bent line's, its left and right the ribbon's ends; a box
 * broken across the frames of a thread is open where it breaks, as across columns. Stroked, it is
 * drawn by edge (paint_edges), so a gradient on its stroke spans the whole box bent. */
static litryn_result paint_bent_box(paint_stream *t, const litryn_paragraph_box *box,
                                    const litryn_layout_unit rect[4], bool open_top,
                                    bool open_bottom, size_t frame, litryn_layout_unit left,
                                    litryn_layout_unit anchor)
{
    litryn_native_scene *s = t->s;
    REQUIRE(t->publishing && !t->bend);
    box_bend b = {.left = left, .anchor = anchor};
    litryn_vector chords = {0};
    litryn_vector whole = {0};
    litryn_result r = litryn_vector_init(&chords, s->allocator, sizeof(litryn_path_chord),
                                         _Alignof(litryn_path_chord));
    r = r == LITRYN_OK ? litryn_vector_init(&whole, s->allocator, sizeof(litryn_path_segment),
                                            _Alignof(litryn_path_segment))
                       : r;
    r = r == LITRYN_OK ? litryn_publishing_frame_path(t->publishing, frame, &chords, &b.path) : r;
    b.chords = chords.data;
    b.chord_count = chords.length;
    litryn_path_segment square[5];
    r = r == LITRYN_OK && rect[0] < rect[2] && rect[1] < rect[3]
            ? litryn_path_rectangle_segments(rect[0], rect[1], rect[2], rect[3], square)
            : r;
    if (r == LITRYN_OK && rect[0] < rect[2] && rect[1] < rect[3])
    {
        r = litryn_glyph_geometry_path_outline(&b.path, b.chords, b.chord_count, left, anchor,
                                               square, 5, &whole);
        r = r == LITRYN_OK && !litryn_path_bounds(whole.data, whole.length, b.bounds)
                ? LITRYN_ERROR_INVALID_ARGUMENT
                : r;
        if (r == LITRYN_OK)
        {
            const litryn_layout_unit *span = t->edge_span;
            t->bend = &b;
            t->edge_span = b.bounds;
            r = paint_box_part(t, box, rect, open_top, open_bottom);
            t->bend = NULL;
            t->edge_span = span;
        }
    }
    litryn_vector_destroy(&whole);
    litryn_vector_destroy(&chords);
    return r;
}

/* The parts of a table (LANGUAGE §8) that stand at display line line.
 * Each record names a box painted as a frame's is. */
static litryn_result paint_table_records(paint_stream *t, const litryn_native_presentation *owner,
                                         size_t line)
{
    const litryn_native_table_part *parts = owner->table_parts.data;
    size_t lo = 0;
    size_t hi = owner->table_parts.length;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (parts[mid].line < line)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    const litryn_stop_table *graph = t->stops;
    litryn_result painted = LITRYN_OK;
    for (size_t i = lo;
         painted == LITRYN_OK && i < owner->table_parts.length && parts[i].line == line; ++i)
    {
        const litryn_native_table_part *part = &parts[i];
        const litryn_native_table_paint *records = part->paints;
        t->stops = part->stops;
        for (size_t r = 0; painted == LITRYN_OK && r < part->count; ++r)
        {
            const bool spanned = records[r].span[0] < records[r].span[2];
            t->edge_span = spanned ? records[r].span : NULL;
            painted =
                records[r].box < part->box_count
                    ? paint_box_part(t, part->boxes + records[r].box, records[r].rect, false, false)
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            t->edge_span = NULL;
        }
    }
    t->stops = graph;
    return painted;
}

/* The paragraph boxes of the lines this layer paints (LANGUAGE §6): the scene's lines from
 * `before` on whose frame is on `page` at `paint`. Each run of paragraphs sharing a box draws one
 * part in every column it has lines in: across the column (`box-width: column`), as far as its
 * lines' text reaches (`text`) or that length from the column's start, from its first line's top
 * to its last line's bottom in that column, or its drop cap's there, widened by its inset where the
 * run starts and ends, within the column. Behind the text, after the frame's own paint. */
static litryn_result paint_paragraph_boxes(paint_stream *t, size_t page, unsigned paint)
{
    if (!t->boxes)
    {
        return LITRYN_OK;
    }
    litryn_native_scene *s = t->s;
    const litryn_native_scene_run *runs = s->runs.data;
    const child *children = s->children.data;
    size_t at = t->run; /* The run of the line being read. */
    size_t k = t->before;
    while (k < s->line_count)
    {
        TRY(charge(s, 1));
        const litryn_native_scene_run *lines =
            litryn_native_scene_run_at(runs, s->runs.length, k, &at);
        const litryn_native_scene_ref ref = litryn_native_scene_run_line(lines, k);
        const child *c = &children[ref.story];
        const litryn_text_display_view *d = &c->display;
        if (lines->page != page || lines->paint != paint)
        {
            break;
        }
        const litryn_native_presentation *owner = c->owner;
        if (!owner->table_parts.length && !owner->line_runs.length)
        {
            k = lines->first_line + lines->count; /* Its text holds no table and no box. */
            continue;
        }
        if (owner->table_parts.length)
        {
            /* The tables whose first placed line this is, behind every line. */
            TRY(paint_table_records(t, owner, ref.local));
        }
        const size_t run = ref.local < owner->line_runs.length
                               ? ((const size_t *)owner->line_runs.data)[ref.local]
                               : 0;
        if (!run || !d->framed)
        {
            ++k;
            continue;
        }
        const size_t frame = lines->frame;
        const litryn_publishing_frame *f =
            litryn_publishing_frame_at(t->model->order, frame).definition;
        REQUIRE(run <= owner->box_runs.length);
        const litryn_native_box_run *r =
            &((const litryn_native_box_run *)owner->box_runs.data)[run - 1];
        REQUIRE(r->box < owner->boxes.length);
        const litryn_paragraph_box *box =
            &((const litryn_paragraph_box *)owner->boxes.data)[r->box];
        /* Lanes paint their box across their column (litryn_text_display_view.lanes); a
         * nudged line stands in it where layout placed it (box_column). */
        const litryn_line_box column = box_column(d, ref.local);
        const litryn_glyph_geometry_line begins = litryn_text_display_line_at(d, ref.local);
        litryn_layout_unit top = begins.block_start - begins.nudge[1];
        litryn_layout_unit bottom = begins.block_end - begins.nudge[1] + begins.rest;
        size_t first = begins.input_line;
        size_t last = first;
        size_t e = k + 1;
        for (; e < s->line_count; ++e)
        {
            const litryn_native_scene_ref next = litryn_native_scene_run_line(
                litryn_native_scene_run_at(runs, s->runs.length, e, &at), e);
            if (next.story == ref.story && next.local < owner->line_apart.length &&
                ((const bool *)owner->line_apart.data)[next.local])
            {
                continue; /* Moved apart from the box, it stands in no part of it. */
            }
            if (next.story != ref.story || next.local >= owner->line_runs.length ||
                ((const size_t *)owner->line_runs.data)[next.local] != run ||
                !same_column(box_column(d, next.local), column))
            {
                break;
            }
            TRY(charge(s, 1));
            const litryn_glyph_geometry_line line = litryn_text_display_line_at(d, next.local);
            const litryn_layout_unit line_top = line.block_start - line.nudge[1];
            const litryn_layout_unit line_bottom = line.block_end - line.nudge[1] + line.rest;
            top = line_top < top ? line_top : top;
            bottom = line_bottom > bottom ? line_bottom : bottom;
            first = line.input_line < first ? line.input_line : first;
            last = line.input_line > last ? line.input_line : last;
        }
        const bool open_top = first > r->first;
        const bool open_bottom = last < r->last;
        litryn_layout_unit inset[4] = {0};
        for (size_t side = 0; side < 4; ++side)
        {
            if (box->inset[side].absolute.numerator)
            {
                TRY(litryn_layout_from_length(box->inset[side], &inset[side]));
            }
        }
        /* On a path the column is the line unbent at the path's bounds (LITRYN_PUBLISHING_ALONG_
         * EXTENT), which nothing paints: its insets widen the line wherever it stands. */
        if (!open_top)
        {
            top = top - column.top > inset[0] || f->along ? top - inset[0] : column.top;
        }
        if (!open_bottom)
        {
            bottom =
                column.bottom - bottom > inset[2] || f->along ? bottom + inset[2] : column.bottom;
        }
        /* In a table's cell, the cell's content stands for the column, moved with its table's
         * nudge as the cell's own paint is (litryn_native_box_run.cell_left). */
        const bool in_cell = r->cell_left < r->cell_right;
        const litryn_layout_unit *nudge = litryn_text_display_line_placed(d, ref.local)->nudge;
        const litryn_layout_unit left =
            in_cell ? column.left + r->cell_left + nudge[0] : column.left;
        const litryn_layout_unit right =
            in_cell ? column.left + r->cell_right + nudge[0] : column.right;
        if (in_cell)
        {
            top += nudge[1];
            bottom += nudge[1];
        }
        litryn_layout_unit rect[4] = {left, top, right, bottom};
        if (box->width_kind == 1 && r->text_left <= r->text_right)
        {
            rect[0] = column.left + r->text_left - inset[3] + (in_cell ? nudge[0] : 0);
            rect[2] = column.left + r->text_right + inset[1] + (in_cell ? nudge[0] : 0);
        }
        else if (box->width_kind == 2)
        {
            /* A length from the start edge: its right one where the part's first line is right
             * to left. */
            litryn_layout_unit width = 0;
            TRY(litryn_layout_from_length(box->width, &width));
            if (litryn_text_display_line_placed(d, ref.local)->right_to_left)
            {
                rect[0] = right - width;
            }
            else
            {
                rect[2] = left + width;
            }
        }
        if (f->along && litryn_text_display_line_placed(d, ref.local)->turned)
        {
            /* On a path: its anchor line, where its clusters' anchors stand (litryn_glyph_turn);
             * an empty line's is its baseline, as it has no face to move it by. */
            litryn_layout_unit anchor = litryn_text_display_line_placed(d, ref.local)->baseline;
            const litryn_glyph_geometry_line on = litryn_text_display_line_at(d, ref.local);
            for (size_t q = on.first_cluster; q < on.first_cluster + on.cluster_count; ++q)
            {
                TRY(charge(s, 1));
                const litryn_text_display_page_records *pr = litryn_text_display_page_of(d, q, 0);
                const litryn_text_display_cluster cl =
                    litryn_text_display_page_cluster(pr, q - pr->first_cluster);
                litryn_glyph_turn turn;
                if (litryn_text_display_cluster_turn(pr, &cl, &turn))
                {
                    anchor = turn.anchor[1];
                    break;
                }
            }
            const litryn_stop_table *graph = t->stops;
            t->stops = &owner->stops;
            const litryn_result painted =
                paint_bent_box(t, box, rect, open_top, open_bottom, frame, column.left, anchor);
            t->stops = graph;
            TRY(painted);
        }
        else
        {
            const litryn_stop_table *graph = t->stops;
            t->stops = &owner->stops;
            const litryn_result painted = paint_box_part(t, box, rect, open_top, open_bottom);
            t->stops = graph;
            TRY(painted);
        }
        k = e;
    }
    return LITRYN_OK;
}

static litryn_result paint_artwork(paint_stream *t, size_t owner, unsigned depth);
static litryn_result paint_artwork_placed(paint_stream *t, size_t owner, unsigned depth,
                                          const litryn_publishing_placement *placement);
static litryn_result paint_artwork_part(paint_stream *t, size_t owner, unsigned depth,
                                        const litryn_publishing_placement *placement,
                                        unsigned part);

/* A group with a shadow or a glow over something it paints (its bounds are all zero otherwise), or
 * over a frame's text, whose ink paint bounds. */
static bool group_shaded(const litryn_publishing_view *model, const litryn_publishing_node *node)
{
    const litryn_publishing_effect *e = litryn_publishing_node_effect(model, node);
    const int64_t *b = e->shade_bounds;
    return litryn_publishing_effect_shaded(e) &&
           (b[0] || b[1] || b[2] || b[3] || e->shade_paint_bounds || e->shade_device);
}

/* Open a group's scope, defining its mask first. A neutral group opens nothing. A shaded group
 * (LANGUAGE §5: effects after the transform, before opacity and blend) opens two: an outer one
 * with its opacity and blend, then its shadow's and glow's image records, filled when its content
 * is known (close_group), then the inner one with its transform, clip and fit. */
static litryn_result open_group(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    const litryn_publishing_view *model = t->model;
    const litryn_publishing_effect *e = litryn_publishing_node_effect(model, node);
    litryn_text_svg_scope scope = {.blend = e->blend};
    scope.matrix = e->matrix;
    scope.opacity = e->has_opacity ? e->opacity_fixed : LITRYN_AFFINE_ONE;
    const bool shaded = group_shaded(model, node);
    if (shaded && t->shading)
    {
        /* A shaded group inside another: the outer one's state waits (close_group). */
        REQUIRE(t->outer_count < sizeof(t->outer) / sizeof(t->outer[0]));
        shade_level *held = &t->outer[t->outer_count++];
        memcpy(held->images, t->shade_images, sizeof(held->images));
        held->inner = t->shade_inner;
        held->effect = t->shade_effect;
        held->device = t->shade_device;
        held->map = t->shade_map;
        held->refused = t->shade_refused;
    }
    if (shaded)
    {
        t->shade_effect = e;
        t->shade_device = e->shade_device;
        t->shade_refused = LITRYN_PUBLISHING_HINT_NONE;
        t->shade_map = litryn_affine_identity();
        if (e->shade_device)
        {
            /* Page space: every scope open around the group, outermost first, from those around
             * the place a figure set in text stands in (figure_scopes). A mask's body paints in
             * the coordinates of the scope it masks, whose map stands for its definition. */
            const litryn_text_svg_graphic *records = t->s->graphics.data;
            t->shade_map = t->figure ? t->figure_map : t->shade_map;
            t->shade_refused = t->figure && t->figure_masked ? LITRYN_PUBLISHING_HINT_EFFECT_PLACE
                                                             : t->shade_refused;
            for (unsigned k = 0; k < t->open_count; ++k)
            {
                const litryn_text_svg_graphic *g = &records[t->open[k]];
                const litryn_affine *map =
                    g->op == LITRYN_TEXT_SVG_MASK_OPEN ? &t->mask_maps[k] : &g->scope.matrix;
                litryn_affine product;
                TRY(litryn_affine_multiply(&t->shade_map, map, &product));
                t->shade_map = product;
            }
        }
        const litryn_text_svg_scope outer = {
            .matrix = litryn_affine_identity(), .opacity = scope.opacity, .blend = scope.blend};
        TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &outer));
        for (unsigned which = 0; which < LITRYN_PUBLISHING_SHADES; ++which)
        {
            t->shade_images[which] = SIZE_MAX;
            if (e->shade[which].present)
            {
                t->shade_images[which] = t->s->graphics.length;
                const litryn_text_svg_graphic waiting = {
                    .source = t->next_source++, .page = t->page, .before_line = t->before};
                TRY(litryn_native_scene_stream_add(t, &waiting));
            }
        }
        scope.opacity = LITRYN_AFFINE_ONE;
        scope.blend = LITRYN_PUBLISHING_BLEND_NORMAL;
        t->shading = true;
        t->shade_images[LITRYN_PUBLISHING_SHADES] = SIZE_MAX;
        if (e->has_feather)
        {
            /* A feather: the group through a soft mask of its own coverage, defined here and named
             * by a scope of its own in the parent's coordinates. */
            const unsigned feather = ++t->masks;
            const litryn_text_svg_graphic definition = {.op = LITRYN_TEXT_SVG_MASK_OPEN,
                                                        .source = feather - 1,
                                                        .page = t->page,
                                                        .before_line = t->before};
            TRY(litryn_native_scene_stream_add(t, &definition));
            t->mask_maps[t->open_count - 1] = litryn_affine_identity();
            t->shade_images[LITRYN_PUBLISHING_SHADES] = t->s->graphics.length;
            const litryn_text_svg_graphic waiting = {
                .source = t->next_source++, .page = t->page, .before_line = t->before};
            TRY(litryn_native_scene_stream_add(t, &waiting));
            TRY(stream_op(t, LITRYN_TEXT_SVG_MASK_CLOSE, NULL));
            const litryn_text_svg_scope masked = {
                .matrix = litryn_affine_identity(), .opacity = LITRYN_AFFINE_ONE, .mask = feather};
            TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &masked));
        }
    }
    /* A shaded group's content starts at its own mask's definition, else at its inner scope. */
    t->shade_inner = shaded ? t->s->graphics.length : t->shade_inner;
    if (e->mask != SIZE_MAX)
    {
        scope.mask = ++t->masks;
        /* Its source holds this ordinal until the page's records are in their final order. */
        litryn_text_svg_graphic definition = {.op = LITRYN_TEXT_SVG_MASK_OPEN,
                                              .source = scope.mask - 1,
                                              .page = t->page,
                                              .before_line = t->before};
        TRY(litryn_native_scene_stream_add(t, &definition));
        /* Its body paints in the masked scope's coordinates, which open after it. */
        t->mask_maps[t->open_count - 1] = scope.matrix;
        TRY(paint_artwork(t, e->mask, depth + 1));
        TRY(stream_op(t, LITRYN_TEXT_SVG_MASK_CLOSE, NULL));
    }
    if (e->clip != SIZE_MAX)
    {
        const litryn_publishing_shape *shape = &model->shapes[e->clip];
        scope.clipped = true;
        scope.clip = t->paths + shape->segments;
        scope.clip_count = shape->segment_count;
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
    if (e->fit == LITRYN_PUBLISHING_FIT_NONE)
    {
        return LITRYN_OK;
    }
    /* Its children fitted into its box: inside the clip and mask, which are in the box's
     * coordinates (LANGUAGE §5). */
    const litryn_text_svg_scope fit = {.matrix = e->fit_matrix, .opacity = LITRYN_AFFINE_ONE};
    return stream_op(t, LITRYN_TEXT_SVG_OPEN, &fit);
}

static litryn_result lines_figures(paint_stream *t, size_t from, size_t to, size_t sorted);

/* Whether record `a` stands after record `b`: by page, then by the line each precedes. */
static bool record_after(const litryn_text_svg_graphic *a, const litryn_text_svg_graphic *b)
{
    return a->page != b->page ? a->page > b->page : a->before_line > b->before_line;
}

/* Records [from, added), which stand in order, and those added after them, by page and then by the
 * line each precedes: stable, so a figure's records stay contiguous and after what was already
 * there. */
static litryn_result sort_records(litryn_native_scene *s, size_t from, size_t added)
{
    litryn_text_svg_graphic *all = s->graphics.data;
    const size_t end = s->graphics.length;
    for (size_t i = added + 1; i < end; ++i)
    {
        TRY(charge(s, 1));
        const litryn_text_svg_graphic held = all[i];
        size_t j = i;
        for (; j > added && record_after(&all[j - 1], &held); --j)
        {
            TRY(charge(s, 1));
            all[j] = all[j - 1];
        }
        if (j != i)
        {
            all[j] = held;
        }
    }
    if (added == end || added == from || !record_after(&all[added - 1], &all[added]))
    {
        return LITRYN_OK;
    }
    /* The two runs merged from their ends, the added one held aside. */
    litryn_vector aside;
    TRY(litryn_vector_init(&aside, s->allocator, sizeof(litryn_text_svg_graphic),
                           _Alignof(litryn_text_svg_graphic)));
    litryn_result r = litryn_vector_append(&aside, all + added, end - added);
    const litryn_text_svg_graphic *held = aside.data;
    for (size_t i = added, j = end - added, out = end; r == LITRYN_OK && j;)
    {
        r = charge(s, 1);
        const bool first = i > from && record_after(&all[i - 1], &held[j - 1]);
        all[--out] = first ? all[--i] : held[--j];
    }
    litryn_vector_destroy(&aside);
    return r;
}

/* The figures and objects set in a shaded group's text, painted inside it before its effects are
 * computed, so the effects cover them as they cover the rest of what the group paints: each where
 * collect_figures would paint it, after every record that precedes its line (the records sorted
 * as collect_figures sorts them, so in the same scopes). Only records past the group's open scopes
 * move, so every held index stays. */
static litryn_result shade_figures(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    const size_t from =
        ((const litryn_text_svg_graphic *)s->graphics.data)[t->shade_inner].before_line;
    const size_t to = t->before;
    const size_t start = s->graphics.length;
    const bool non_printing = t->non_printing;
    REQUIRE(from <= to && to <= s->line_count);
    TRY(lines_figures(t, from, to, 0));
    t->before = to;
    t->non_printing = non_printing;
    return sort_records(s, t->shade_inner, start);
}

/* Close what open_group opened: one scope, and a fitted group's second; a shaded group's effects
 * then its outer scope, its text's figures and objects painted first (shade_figures). */
static litryn_result close_group(paint_stream *t, const litryn_publishing_node *node)
{
    const litryn_publishing_effect *e = litryn_publishing_node_effect(t->model, node);
    if (group_shaded(t->model, node))
    {
        TRY(shade_figures(t));
    }
    if (e->fit != LITRYN_PUBLISHING_FIT_NONE)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    if (!group_shaded(t->model, node))
    {
        return LITRYN_OK;
    }
    TRY(litryn_native_scene_shade_paint(t, node));
    t->shading = t->outer_count != 0;
    if (t->outer_count)
    {
        const shade_level *held = &t->outer[--t->outer_count];
        memcpy(t->shade_images, held->images, sizeof(held->images));
        t->shade_inner = held->inner;
        t->shade_effect = held->effect;
        t->shade_device = held->device;
        t->shade_map = held->map;
        t->shade_refused = held->refused;
    }
    if (e->has_feather)
    {
        TRY(stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL));
    }
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}

/* A neutral group opens nothing. */
static bool group_has_scope(const litryn_publishing_view *model, const litryn_publishing_node *node)
{
    return !litryn_publishing_effect_is_neutral(litryn_publishing_node_effect(model, node));
}

/* A leaf with effects paints as the single child of a group with those effects, so the two cannot
 * differ; a neutral leaf opens nothing. */
static litryn_result leaf_open(paint_stream *t, const litryn_publishing_node *node, unsigned depth)
{
    return group_has_scope(t->model, node) ? open_group(t, node, depth) : LITRYN_OK;
}

static litryn_result leaf_close(paint_stream *t, const litryn_publishing_node *node)
{
    return group_has_scope(t->model, node) ? close_group(t, node) : LITRYN_OK;
}

/* A decoration's own box for a leaf of its artwork with `area:`, on a page of side `side`. */
static void placed_graphic(const litryn_publishing_view *model,
                           const litryn_publishing_placement *placement,
                           const litryn_publishing_node *node, unsigned side,
                           litryn_publishing_graphic *row)
{
    for (size_t k = 0; placement && k < placement->override_count; ++k)
    {
        const litryn_publishing_placement_override *o =
            &model->placement_overrides[placement->first_override + k];
        if (o->target != (size_t)(node - model->nodes) || !litryn_publishing_override_on(o, side))
        {
            continue;
        }
        for (size_t field = 0; field < 4; ++field)
        {
            if (o->specified & (1u << field))
            {
                row->lengths[field] = o->lengths[field];
            }
        }
    }
}

#if LITRYN_NATIVE_RASTER
static void placed_image(const litryn_publishing_view *model,
                         const litryn_publishing_placement *placement,
                         const litryn_publishing_node *node, unsigned side,
                         litryn_publishing_image *row)
{
    for (size_t k = 0; placement && k < placement->override_count; ++k)
    {
        const litryn_publishing_placement_override *o =
            &model->placement_overrides[placement->first_override + k];
        if (o->target != (size_t)(node - model->nodes) || !litryn_publishing_override_on(o, side))
        {
            continue;
        }
        for (size_t field = 0; field < 4; ++field)
        {
            if (o->specified & (1u << field))
            {
                row->lengths[field] = o->lengths[field];
            }
        }
    }
}
#endif

/* An \artwork's own tree, in order, with no page of its own: it paints where it is used. */
/* The side of the page being painted (LANGUAGE §7), which picks a decoration's box by side. */
static unsigned stream_side(const paint_stream *t)
{
    return t->page < t->model->page_count
               ? litryn_publishing_page_definition_at(t->model->order, t->page)->side
               : 0u;
}

static litryn_result paint_artwork_placed(paint_stream *t, size_t owner, unsigned depth,
                                          const litryn_publishing_placement *placement)
{
    return paint_artwork_part(t, owner, depth, placement, LITRYN_PUBLISHING_LAYER_DEFAULT);
}

/* The paint position plus one of the text row showing frame `at` of this use on the page being
 * painted, which its own box among the artwork's leaves is stamped with, as a frame's own paint
 * is with its frame's: zero when none shows it (a `\\body` frame without a body, no use). A
 * page's rows come by use and then by frame, so one search finds it; those of the uses written in
 * text behind them, a copy's together (placement_instances). */
static size_t artwork_frame(const paint_stream *t, const litryn_publishing_placement *placement,
                            size_t at)
{
    const litryn_publishing_view *model = t->model;
    if (!placement)
    {
        return 0;
    }
    const size_t use = (size_t)(placement - model->placements);
    const litryn_publishing_page_view page = litryn_publishing_page_at(model->order, t->page);
    const litryn_publishing_instance *rows = model->instances;
    const size_t end = page.first_instance + page.instance_count;
    size_t low = t->copy ? t->copy - 1 : page.first_instance;
    size_t high = t->copy ? low : end;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const litryn_publishing_instance *row = &rows[middle];
        if (!row->in_text &&
            (row->placement != use ? row->placement < use : row->resolved.node < at))
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    while (t->copy && low < end && rows[low].placement == use && rows[low].resolved.node < at)
    {
        ++low;
    }
    if (low == end || rows[low].placement != use || rows[low].resolved.node != at)
    {
        return 0;
    }
    const litryn_publishing_copy copy =
        litryn_publishing_copy_at(model->order, page.first_copy + (low - page.first_instance));
    return litryn_publishing_frame_at(model->order, copy.frame).paint + 1u;
}

/* An artwork's leaves in order; with `part` a document layer, only its top-level children on
 * that layer (litryn_publishing_layer.part), so that it paints layer by layer. */
static litryn_result paint_artwork_part(paint_stream *t, size_t owner, unsigned depth,
                                        const litryn_publishing_placement *placement, unsigned part)
{
    const litryn_publishing_view *model = t->model;
    REQUIRE(depth <= LITRYN_PUBLISHING_GROUP_DEPTH && owner < model->owner_count);
    const litryn_publishing_owner *o = &model->owners[owner];
    size_t open[LITRYN_PUBLISHING_GROUP_DEPTH];
    size_t count = 0;
    for (size_t at = o->first; at < o->end; ++at)
    {
        TRY(charge(t->s, 1));
        while (count && at >= model->nodes[open[count - 1]].end)
        {
            --count;
            TRY(close_group(t, &model->nodes[open[count]]));
        }
        const litryn_publishing_node *node = &model->nodes[at];
        if (part != LITRYN_PUBLISHING_LAYER_DEFAULT && node->parent == SIZE_MAX &&
            (node->layer == LITRYN_PUBLISHING_LAYER_DEFAULT ? (unsigned)model->default_layer
                                                            : node->layer) != part)
        {
            at = node->end - 1; /* Another layer's child, with its subtree. */
            continue;
        }
        if (node->kind == LITRYN_PUBLISHING_NODE_GROUP)
        {
            if (group_has_scope(model, node))
            {
                REQUIRE(count < LITRYN_PUBLISHING_GROUP_DEPTH);
                TRY(open_group(t, node, depth));
                open[count++] = at;
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_INSTANCE)
        {
            const litryn_publishing_placement *inner = &model->placements[node->object];
            TRY(leaf_open(t, node, depth));
            TRY(paint_artwork_placed(t, inner->artwork, depth + 1, inner));
            TRY(leaf_close(t, node));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_GRAPHIC)
        {
            litryn_publishing_graphic local = model->graphics[node->object];
            placed_graphic(model, placement, node, stream_side(t), &local);
            const litryn_publishing_part_view parts =
                litryn_publishing_graphic_parts(model, &local);
            TRY(leaf_open(t, node, depth));
            TRY(paint_shape(t, &local, &parts, t->next_source++, NULL));
            TRY(leaf_close(t, node));
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_TEXT)
        {
            /* A frame's own paint where it stands among the artwork's leaves, in its box as this
             * use resolves it (its inputs and a decoration's area); its text paints later, over
             * the artwork's leaves, as the use's items. */
            const litryn_publishing_furniture *item = &model->furniture[node->object];
            if (item->paint_box)
            {
                /* Its box and its paint as this use's inputs give them (placed_graphic). */
                REQUIRE(item->paint_box <= model->frame_paint_count);
                litryn_publishing_graphic local = model->frame_paints[item->paint_box - 1];
                memcpy(local.lengths, item->lengths, sizeof(item->lengths));
                placed_graphic(model, placement, node, stream_side(t), &local);
                const litryn_publishing_part_view parts =
                    litryn_publishing_graphic_parts(model, &local);
                TRY(leaf_open(t, node, depth));
                /* Stamped with the frame of its text row, so Layers' Hide takes it with that
                 * text (litryn_text_svg_graphic.frame). */
                const size_t outer = t->frame;
                t->frame = artwork_frame(t, placement, at);
                const litryn_result painted =
                    local.paints & (LITRYN_PUBLISHING_FILLED | LITRYN_PUBLISHING_STROKED)
                        ? paint_shape(t, &local, &parts, t->next_source++, NULL)
                        : LITRYN_OK;
                t->frame = outer;
                TRY(painted);
                TRY(leaf_close(t, node));
            }
        }
        else if (node->kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
#if LITRYN_NATIVE_RASTER
            litryn_publishing_image local = model->images[node->object];
            placed_image(model, placement, node, stream_side(t), &local);
            TRY(leaf_open(t, node, depth));
            TRY(paint_image(t, &local, t->next_source++));
            TRY(leaf_close(t, node));
#else
            return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
        }
    }
    while (count)
    {
        --count;
        TRY(close_group(t, &model->nodes[open[count]]));
    }
    return LITRYN_OK;
}

static litryn_result paint_artwork(paint_stream *t, size_t owner, unsigned depth)
{
    return paint_artwork_placed(t, owner, depth, NULL);
}

/* Where a figure's or an object's box stands in its frame's coordinates, as its line's do: its top
 * left (x, y), and the turn of a turned table cell applied after (identity upright). One that
 * stands apart from its lines stands where layout stood it, `line` unread; an object paragraph's
 * box at its line's top; an inline object's on its baseline where its cluster starts (LANGUAGE
 * §5); each moved by its nudge from there. Paint (figure_paint) and the places of an artwork's text
 * there (collect_text_places) read it alike. */
static litryn_result figure_origin(const litryn_native_figure *figure,
                                   const litryn_glyph_geometry_line *line,
                                   litryn_layout_unit *out_x, litryn_layout_unit *out_y,
                                   litryn_affine *out_turn)
{
    if (figure->apart)
    {
        *out_x = figure->left;
        *out_y = figure->top;
        *out_turn = litryn_affine_identity();
        return LITRYN_OK;
    }
    litryn_layout_unit x = line->inline_origin;
    litryn_layout_unit y = line->block_start;
    if (figure->in_line)
    {
        litryn_layout_unit height;
        TRY(litryn_layout_from_length(figure->height, &height));
        x = figure->inline_start;
        y = line->baseline - height;
    }
    /* Its nudge, from there (LANGUAGE §5); in a turned cell, turned with its line. */
    if ((figure->nudge[0] > 0 && x > INT64_MAX - figure->nudge[0]) ||
        (figure->nudge[0] < 0 && x < INT64_MIN - figure->nudge[0]) ||
        (figure->nudge[1] > 0 && y > INT64_MAX - figure->nudge[1]) ||
        (figure->nudge[1] < 0 && y < INT64_MIN - figure->nudge[1]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    x += figure->nudge[0];
    y += figure->nudge[1];
    /* In a turned table cell, placed unturned and then turned with its line's glyphs: p stands at
     * place + axes(p - anchor), the map axes p + place - axes anchor (litryn_native_figure.axes).
     */
    litryn_affine turn = litryn_affine_identity();
    if (figure->axes[0] || figure->axes[1])
    {
        int64_t at[2];
        TRY(litryn_turn_apply(figure->axes, figure->anchor[0], figure->anchor[1], at));
        if ((at[0] < 0 && figure->place[0] > INT64_MAX + at[0]) ||
            (at[0] > 0 && figure->place[0] < INT64_MIN + at[0]) ||
            (at[1] < 0 && figure->place[1] > INT64_MAX + at[1]) ||
            (at[1] > 0 && figure->place[1] < INT64_MIN + at[1]))
        {
            return LITRYN_ERROR_LIMIT;
        }
        turn = (litryn_affine){.a = figure->axes[0],
                               .b = figure->axes[1],
                               .c = figure->axes[2],
                               .d = figure->axes[3],
                               .e = figure->place[0] - at[0],
                               .f = figure->place[1] - at[1]};
    }
    *out_x = x;
    *out_y = y;
    *out_turn = turn;
    return LITRYN_OK;
}

/* The line a figure that stands in its lines is placed by; one apart is placed by none. */
static litryn_glyph_geometry_line figure_line(const litryn_native_figure *figure,
                                              const litryn_text_display_view *display)
{
    return figure->apart ? (litryn_glyph_geometry_line){0}
                         : litryn_text_display_line_at(display, figure->line);
}

litryn_result litryn_native_figure_top_left(const litryn_native_figure *figure,
                                            const litryn_text_display_view *display,
                                            litryn_layout_unit *out_x, litryn_layout_unit *out_y)
{
    if (!figure || !display || !out_x || !out_y || figure->axes[0] || figure->axes[1] ||
        (!figure->apart && figure->line >= display->line_count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_line line = figure_line(figure, display);
    litryn_affine turn;
    return figure_origin(figure, &line, out_x, out_y, &turn);
}

size_t litryn_native_artwork_index(const litryn_publishing_view *model, const char *resource)
{
    for (size_t i = 0; i < model->owner_count; ++i)
    {
        if (litryn_publishing_artwork_is(&model->owners[i], resource))
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* The placement of the use artwork `owner` draws, when it is of an artwork holding text and written
 * in text (a `used` owner); SIZE_MAX for any other. */
static litryn_result text_use(const litryn_publishing_view *model, size_t owner, size_t *out)
{
    *out = SIZE_MAX;
    const litryn_publishing_owner *o = &model->owners[owner];
    if (!o->used || o->first >= o->end || o->first >= model->node_count ||
        model->nodes[o->first].kind != LITRYN_PUBLISHING_NODE_INSTANCE)
    {
        return LITRYN_OK;
    }
    const size_t placement = model->nodes[o->first].object;
    REQUIRE(placement < model->placement_count);
    const size_t artwork = model->placements[placement].artwork;
    bool text = false;
    for (size_t at = artwork < model->owner_count ? model->owners[artwork].first : 0;
         artwork < model->owner_count && at < model->owners[artwork].end && !text; ++at)
    {
        text = model->nodes[at].kind == LITRYN_PUBLISHING_NODE_TEXT;
    }
    *out = text ? placement : SIZE_MAX;
    return LITRYN_OK;
}

/* Of the use a figure shows (text_use), SIZE_MAX for a figure that draws no artwork. */
static litryn_result text_use_of(const litryn_publishing_view *model,
                                 const litryn_native_figure *figure, size_t *out)
{
    *out = SIZE_MAX;
    if (!figure->artwork)
    {
        return LITRYN_OK;
    }
    const size_t owner = litryn_native_artwork_index(model, figure->resource);
    REQUIRE(owner != SIZE_MAX);
    return text_use(model, owner, out);
}

/* Where the text of the artwork whose use `placement` a figure shows (text_use_of) stands: in
 * `host`'s parent's coordinates, the host frame's own scope then the figure's place, as
 * figure_paint opens them. */
static litryn_result text_place_of(const litryn_publishing_view *model, size_t placement,
                                   const litryn_native_figure *figure,
                                   const litryn_glyph_geometry_line *line, size_t host, size_t page,
                                   litryn_publishing_text_place *out)
{
    /* Text repeated by a use holds none (the graph refuses it there, text_uses). */
    REQUIRE(host < model->frame_count &&
            !litryn_publishing_frame_at(model->order, host).definition->instance);
    litryn_layout_unit x;
    litryn_layout_unit y;
    litryn_affine turn;
    TRY(figure_origin(figure, line, &x, &y, &turn));
    litryn_affine placed = litryn_affine_identity();
    placed.e = x;
    placed.f = y;
    litryn_affine local;
    TRY(litryn_affine_multiply(&turn, &placed, &local));
    /* The host's own scope, which its lines and this figure's paint stand inside. */
    const size_t node = litryn_publishing_frame_at(model->order, host).definition->node;
    litryn_affine scope = litryn_affine_identity();
    if (node < model->node_count && group_has_scope(model, &model->nodes[node]))
    {
        scope = litryn_publishing_node_effect(model, &model->nodes[node])->matrix;
    }
    *out = (litryn_publishing_text_place){.placement = placement, .page = page, .frame = host};
    return litryn_affine_multiply(&scope, &local, &out->matrix);
}

/* The frame a figure of `c` stands in: where layout stood one apart from its lines, else its
 * line's. */
static size_t figure_host(const child *c, const litryn_native_figure *figure)
{
    return figure->apart ? litryn_text_stand_frame(c->stand, figure->frame)
                         : litryn_native_line_frame(&c->display, c->stand, figure->line);
}

/* The places of every copy of a use of an artwork holding text written in text (text_use_of):
 * each story's figures in its line order, then those its table's repeated rows paint again, as
 * paint shows them (figure_uses, repeat_figures), story by story. On a pending page the line of
 * such a use is placed (litryn_input_places_of), another figure's need not be. */
static litryn_result collect_text_places(litryn_native_scene *s,
                                         const litryn_publishing_view *model)
{
    litryn_vector_clear(&s->text_places);
    if (!model->text_uses)
    {
        return LITRYN_OK;
    }
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const child *c = &children[i];
        const litryn_native_figure *list = c->owner->figures.data;
        for (size_t f = 0; f < c->owner->figures.length; ++f)
        {
            TRY(charge(s, 1));
            REQUIRE(list[f].apart || list[f].line < c->placed_lines);
            size_t placement;
            TRY(text_use_of(model, &list[f], &placement));
            if (list[f].unplaced || placement == SIZE_MAX)
            {
                continue;
            }
            const size_t host = figure_host(c, &list[f]);
            REQUIRE(host < model->frame_count);
            litryn_publishing_text_place place;
            const litryn_glyph_geometry_line line = figure_line(&list[f], &c->display);
            TRY(text_place_of(model, placement, &list[f], &line, host,
                              litryn_publishing_frame_at(model->order, host).page, &place));
            TRY(litryn_vector_append(&s->text_places, &place, 1));
        }
        const litryn_native_table_repeat *repeats = c->owner->table_repeats.data;
        for (size_t k = 0; k < c->owner->table_repeats.length; ++k)
        {
            const litryn_native_table_repeat *r = &repeats[k];
            REQUIRE(r->line < c->display.line_count && r->anchor < c->display.line_count);
            size_t lo = 0;
            size_t hi = c->owner->figures.length; /* In line order (repeat_figures). */
            while (lo < hi)
            {
                const size_t mid = lo + (hi - lo) / 2;
                if (list[mid].line < r->line)
                {
                    lo = mid + 1;
                }
                else
                {
                    hi = mid;
                }
            }
            for (size_t f = lo; f < c->owner->figures.length && list[f].line == r->line; ++f)
            {
                TRY(charge(s, 1));
                size_t placement;
                TRY(text_use_of(model, &list[f], &placement));
                if (list[f].apart || list[f].unplaced || placement == SIZE_MAX)
                {
                    continue; /* It stands by the written row only, or its page is pending. */
                }
                /* Moved as its line is onto the repeat's page (repeat_figures). */
                litryn_glyph_geometry_line line = litryn_text_display_line_at(&c->display, r->line);
                line.block_start += r->block_offset;
                line.baseline += r->block_offset;
                line.block_end += r->block_offset;
                line.inline_origin += r->inline_offset;
                litryn_native_figure moved = list[f];
                moved.inline_start += r->inline_offset;
                moved.place[0] += r->inline_offset;
                moved.place[1] += r->block_offset;
                moved.anchor[0] += r->inline_offset;
                moved.anchor[1] += r->block_offset;
                const size_t host = litryn_native_line_frame(&c->display, c->stand, r->anchor);
                REQUIRE(host < model->frame_count);
                litryn_publishing_text_place place;
                TRY(text_place_of(model, placement, &moved, &line, host,
                                  litryn_text_stand_page(c->stand, r->page), &place));
                TRY(litryn_vector_append(&s->text_places, &place, 1));
            }
        }
    }
    return LITRYN_OK;
}

/* The frame whose text a row of a page's tree paints; SIZE_MAX for any other row. */
static size_t row_frame(const litryn_publishing_view *model, const litryn_publishing_layer *row)
{
    return row->kind == LITRYN_PUBLISHING_LAYER_FRAME || row->kind == LITRYN_PUBLISHING_LAYER_REGION
               ? row->object
           : row->kind == LITRYN_PUBLISHING_LAYER_ITEM
               ? litryn_publishing_copy_at(model->order, row->object).frame
               : SIZE_MAX;
}

/* Whether the wrap of object `o` of story `story`, standing in frame `holder` on page `page`, makes
 * a block in a column of another story's text on that page. */
static litryn_result wrap_reaches(litryn_native_scene *s, const litryn_publishing *publishing,
                                  const litryn_publishing_view *model, size_t story,
                                  const litryn_text_layout_object *o, size_t page, size_t holder,
                                  bool *reaches)
{
    *reaches = false;
    const litryn_publishing_page_view sheet = litryn_publishing_page_at(model->order, page);
    for (size_t row = 0; row < sheet.layer_count && !*reaches; ++row)
    {
        const litryn_publishing_layer layer = litryn_publishing_layer_bind(
            model->sequences, &sheet, model->layer_rows[sheet.first_layer + row]);
        const size_t frame = row_frame(model, &layer);
        if (frame >= model->frame_count)
        {
            continue;
        }
        const litryn_publishing_frame_view f = litryn_publishing_frame_at(model->order, frame);
        for (size_t column = 0; f.story != story && column < f.definition->columns && !*reaches;
             ++column)
        {
            TRY(charge(s, 1));
            litryn_publishing_wrap_block block;
            TRY(litryn_publishing_wrap_box(publishing, holder, o->box, &o->wrap, frame, column,
                                           &block, reaches));
        }
    }
    return LITRYN_OK;
}

/* Each object written in text whose wrap reaches another text's column on its page
 * (litryn_publishing_anchor_wrap), where its own text stood it, story by story as written: the next
 * composition stands it there for both. One the graph already gives is none. A story kept from an
 * earlier publication is read again: the columns around it are this graph's. */
static litryn_result collect_anchor_wraps(litryn_native_scene *s,
                                          const litryn_publishing *publishing,
                                          const litryn_publishing_view *model)
{
    litryn_vector_clear(&s->anchor_wraps);
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const litryn_text_stand *stand = children[i].stand;
        const litryn_text_layout_object *list = children[i].owner->objects.data;
        for (size_t k = 0; k < children[i].owner->objects.length; ++k)
        {
            const litryn_text_layout_object *o = &list[k];
            if (o->wrap.kind == LITRYN_PUBLISHING_WRAP_NONE || o->fixed)
            {
                continue;
            }
            const size_t frame = litryn_text_stand_frame(stand, (litryn_text_frame){o->frame});
            const size_t page = litryn_text_stand_page(stand, (litryn_text_page){o->page});
            REQUIRE(frame < model->frame_count && page < model->page_count);
            bool reaches;
            TRY(wrap_reaches(s, publishing, model, i, o, page, frame, &reaches));
            if (!reaches)
            {
                continue;
            }
            litryn_publishing_anchor_wrap place = {
                .story = i,
                /* Its frame by its story's chain, which a graph at other counts keeps. */
                .link = o->frame,
                .frame = frame,
                .page = page,
                .wrap = o->wrap,
                .paragraph = o->paragraph,
                .at = o->at,
                .column = o->column,
                .side = litryn_publishing_page_definition_at(model->order, page)->side,
                .pile = o->pile,
                .reach = o->reach,
                .group = o->group,
                .floor = o->floor};
            memcpy(place.box, o->box, sizeof(place.box));
            TRY(litryn_vector_append(&s->anchor_wraps, &place, 1));
        }
    }
    return LITRYN_OK;
}

#if LITRYN_NATIVE_RASTER
/* The id of a figure's story, copied into its scope: the scene outlives the graph that names it. */
static litryn_result figure_story_named(const paint_stream *t, size_t story,
                                        litryn_text_svg_scope *scope)
{
    litryn_spelling id;
    litryn_spelling_init(&id, t->s->allocator);
    const litryn_result r = litryn_publishing_story_id(t->model->order, story, &id);
    for (size_t i = 0; i + 1 < sizeof(scope->figure_story_id) && id.bytes[i]; ++i)
    {
        scope->figure_story_id[i] = id.bytes[i];
    }
    litryn_spelling_destroy(&id);
    return r;
}

/* One more than the first text row of the copy a figure drawing artwork `owner` shows where it
 * stands, in frame `host` of the page being painted (collect_text_places); zero for one whose
 * artwork holds no text. */
static litryn_result text_copy(const paint_stream *t, const litryn_native_figure *figure,
                               size_t owner, const litryn_glyph_geometry_line *line, size_t host,
                               size_t *out)
{
    *out = 0;
    size_t placement;
    TRY(text_use(t->model, owner, &placement));
    if (placement == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    litryn_publishing_text_place place;
    TRY(text_place_of(t->model, placement, figure, line, host, t->page, &place));
    const litryn_publishing_page_view page = litryn_publishing_page_at(t->model->order, t->page);
    const size_t end = page.first_instance + page.instance_count;
    for (size_t at = page.first_instance; at < end && !*out; ++at)
    {
        const litryn_publishing_instance *row = &t->model->instances[at];
        const litryn_publishing_text_place shown = {row->placement, t->page, row->host,
                                                    row->matrix};
        *out = row->in_text && litryn_publishing_text_places_equal(&shown, &place, 1) ? at + 1 : 0;
    }
    return LITRYN_OK;
}

/* Figure `own` of its story's figures (SIZE_MAX for a repeated row's copy); `index` its ordinal
 * among those that are not anchored objects (SIZE_MAX for an anchored object); `host` the frame it
 * stands in. */
static litryn_result figure_paint(paint_stream *t, const litryn_native_figure *figure,
                                  const litryn_glyph_geometry_line *line, size_t story, size_t host,
                                  size_t index, size_t own)
{
    const litryn_publishing_view *model = t->model;
    litryn_layout_unit x;
    litryn_layout_unit y;
    litryn_affine turn;
    TRY(figure_origin(figure, line, &x, &y, &turn));
    if (figure->artwork)
    {
        const size_t owner = litryn_native_artwork_index(model, figure->resource);
        REQUIRE(owner != SIZE_MAX);
        /* The artwork's origin is the top-left of the figure's box: one translation, once. */
        litryn_text_svg_scope scope = {.matrix = litryn_affine_identity(),
                                       .opacity = LITRYN_AFFINE_ONE,
                                       .figure_story = story,
                                       .figure = index == SIZE_MAX ? 0 : index + 1};
        TRY(figure_story_named(t, story, &scope));
        /* An object in text, named for the editor to select. A free one Select moves, and sizes
         * where its own options size it (litryn_text_paragraph.object_sized): not a path, which
         * its points do, or a call, which takes no option. */
        const bool sized = figure->sized;
        scope.object = own != SIZE_MAX ? own + 1 : 0;
        /* One this document's source does not write is chosen alone (litryn_native_figure.made). */
        scope.made = figure->made;
        scope.free = !scope.object || !figure->free || figure->made ? LITRYN_TEXT_SVG_FREE_NONE
                     : sized                                        ? LITRYN_TEXT_SVG_FREE_SIZE
                                                                    : LITRYN_TEXT_SVG_FREE_MOVE;
        scope.matrix.e = x;
        scope.matrix.f = y;
        const litryn_affine placed = scope.matrix;
        TRY(litryn_affine_multiply(&turn, &placed, &scope.matrix));
        TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &scope));
        TRY(text_copy(t, figure, owner, line, host, &t->copy));
        const litryn_result painted = paint_artwork(t, owner, 0);
        t->copy = 0;
        TRY(painted);
        return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
    }
    /* The figure holds its file as the SHA-256 of the path (a PDF's first page and crop box). */
    const litryn_publishing_resource *declared = NULL;
    for (size_t i = 0; i < model->resource_count && !declared; ++i)
    {
        if (model->resources[i].pdf_page > 1 || model->resources[i].pdf_box)
        {
            continue;
        }
        const char *path = model->resources[i].path;
        unsigned char named[32];
        TRY(litryn_resource_digest((const unsigned char *)path, strlen(path), named));
        if (!memcmp(named, figure->digest, sizeof(named)))
        {
            declared = &model->resources[i];
        }
    }
    REQUIRE(declared);
    litryn_raster_image *selected = NULL;
    litryn_raster_view resource = {0};
    for (size_t at = 0; at < t->resource_count; ++at)
    {
        TRY(charge(t->s, 1));
        const litryn_raster_view candidate = litryn_raster_image_view(t->resources[at]);
        if (!memcmp(candidate.digest, declared->digest, sizeof(declared->digest)))
        {
            selected = t->resources[at];
            resource = candidate;
        }
    }
    REQUIRE(selected);
    /* Fitted into its box at the origin as its group fits it, then moved to the placed line. */
    const litryn_quantity_length box_size[2] = {figure->width, figure->height};
    litryn_publishing_image_box box;
    TRY(litryn_publishing_picture_materialize(box_size, declared,
                                              (litryn_publishing_image_fit)figure->fit,
                                              figure->align, figure->clip, &box));
    litryn_text_svg_scope tagged = {.matrix = turn,
                                    .opacity = LITRYN_AFFINE_ONE,
                                    .figure_story = story,
                                    .figure = index == SIZE_MAX ? 0 : index + 1};
    /* A figure or bare image in text, named for the editor. Only a free image moves and sizes. */
    tagged.object = own != SIZE_MAX ? own + 1 : 0;
    tagged.made = figure->made;
    tagged.free = tagged.object && figure->free && !figure->made ? LITRYN_TEXT_SVG_FREE_SIZE
                                                                 : LITRYN_TEXT_SVG_FREE_NONE;
    TRY(figure_story_named(t, story, &tagged));
    TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &tagged));
    litryn_text_svg_graphic paint = {.source = t->next_source++,
                                     .page = t->page,
                                     .before_line = t->before,
                                     .left = box.frame[0] + x,
                                     .top = box.frame[1] + y,
                                     .right = box.frame[2] + x,
                                     .bottom = box.frame[3] + y};
    image_record(&paint.image, &resource, declared);
    for (size_t i = 0; i < 4; ++i)
    {
        paint.image.clip[i] = box.clip[i] + (i % 2 ? y : x);
        paint.image.image[i] = box.image[i] + (i % 2 ? y : x);
    }
    TRY(litryn_raster_image_retain(selected));
    const litryn_result retained = litryn_vector_append(&t->s->images, &selected, 1);
    if (retained != LITRYN_OK)
    {
        litryn_raster_image_destroy(selected);
        return retained;
    }
    TRY(litryn_native_scene_stream_add(t, &paint));
    /* A figure's picture is no graph image: a refusal of its drawing's text stands at the first
     * image placing the same file, if any. */
    litryn_authored_origin placed = {0};
    for (size_t i = 0; i < model->image_count && !placed.length; ++i)
    {
        placed = memcmp(model->images[i].digest, resource.digest, 32)
                     ? placed
                     : model->images[i].declaration;
    }
    TRY(resource.format == LITRYN_RASTER_SVG
            ? litryn_native_scene_paint_drawing(t, resource.drawing, paint.image.clip,
                                                paint.image.image, paint.source, placed)
            : LITRYN_OK);
    return stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL);
}
#endif

/* The first on page `page` or a later one of the stream's first `sorted` records, which stand by
 * page. */
static size_t page_records(const litryn_native_scene *s, size_t page, size_t sorted)
{
    const litryn_text_svg_graphic *all = s->graphics.data;
    size_t low = 0;
    while (low < sorted)
    {
        const size_t middle = low + (sorted - low) / 2;
        if (all[middle].page < page)
        {
            low = middle + 1;
        }
        else
        {
            sorted = middle;
        }
    }
    return low;
}

/* The mask definitions on page `page` among the stream's first `sorted` records. */
static unsigned page_masks(const litryn_native_scene *s, size_t page, size_t sorted)
{
    const litryn_text_svg_graphic *all = s->graphics.data;
    unsigned masks = 0;
    for (size_t k = page_records(s, page, sorted); k < sorted && all[k].page == page; ++k)
    {
        masks += all[k].op == LITRYN_TEXT_SVG_MASK_OPEN;
    }
    return masks;
}

/* The scopes open where a figure's records will stand once collect_figures sorts them: after
 * every record of page `page` that precedes line `at`, among the first `sorted` records (those
 * the stream had before collect_figures; a figure's own records close what they open). Their
 * product, outermost first, maps the figure's line's coordinates to the page; a mask's body among
 * them has no such map here (`figure_masked`). */
static litryn_result figure_scopes(paint_stream *t, size_t page, size_t at, size_t sorted)
{
    const litryn_text_svg_graphic *all = t->s->graphics.data;
    litryn_affine maps[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 9];
    unsigned masked[4 * LITRYN_PUBLISHING_GROUP_DEPTH + 9];
    size_t depth = 0;
    maps[0] = litryn_affine_identity();
    masked[0] = 0;
    for (size_t i = page_records(t->s, page, sorted); i < sorted; ++i)
    {
        const litryn_text_svg_graphic *g = &all[i];
        if (g->page != page || g->before_line > at)
        {
            break;
        }
        TRY(charge(t->s, 1));
        if (g->op == LITRYN_TEXT_SVG_OPEN || g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            REQUIRE(depth + 1 < sizeof(maps) / sizeof(maps[0]));
            maps[depth + 1] = maps[depth];
            if (g->op == LITRYN_TEXT_SVG_OPEN)
            {
                TRY(litryn_affine_multiply(&maps[depth], &g->scope.matrix, &maps[depth + 1]));
            }
            masked[depth + 1] = masked[depth] + (g->op == LITRYN_TEXT_SVG_MASK_OPEN);
            ++depth;
        }
        else if (g->op == LITRYN_TEXT_SVG_CLOSE || g->op == LITRYN_TEXT_SVG_MASK_CLOSE)
        {
            REQUIRE(depth);
            --depth;
        }
    }
    t->figure_map = maps[depth];
    t->figure_masked = masked[depth] != 0;
    return LITRYN_OK;
}

static int use_order(const void *left, const void *right)
{
    const figure_use *a = left;
    const figure_use *b = right;
    return a->at != b->at         ? (a->at < b->at ? -1 : 1)
           : a->story != b->story ? (a->story < b->story ? -1 : 1)
                                  : (a->figure > b->figure) - (a->figure < b->figure);
}

/* The first of `uses` at `at` or past it. */
static size_t first_use(const litryn_vector *uses, size_t at)
{
    const figure_use *all = uses->data;
    size_t low = 0;
    size_t high = uses->length;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        if (all[middle].at < at)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* Where each story's figures and objects paint, found once for every page: those of exact lines,
 * and the displaced ones standing on an exact page. */
static litryn_result figure_uses(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    const child *children = s->children.data;
    for (size_t i = 0; i < s->children.length; ++i)
    {
        const litryn_text_display_view *d = &children[i].display;
        const litryn_text_stand *stand = children[i].stand;
        const litryn_native_figure *list = children[i].owner->figures.data;
        for (size_t f = 0; f < children[i].owner->figures.length; ++f)
        {
            TRY(charge(s, 1));
            const size_t line = litryn_native_scene_shown_line(s, i, list[f].line);
            figure_use use = {.at = line, .line = line, .story = i, .figure = f};
            if (list[f].displaced)
            {
                if (!litryn_text_display_page_exact(d, list[f].page.own))
                {
                    continue;
                }
                const size_t page = litryn_text_stand_page(stand, list[f].page);
                /* Its line's page is known while that is pending. */
                const size_t own = list[f].line == SIZE_MAX
                                       ? SIZE_MAX
                                       : litryn_native_line_page(d, stand, list[f].line);
                use.at = litryn_text_stand_frame(stand, list[f].frame);
                use.after =
                    own > page ||
                    (own == page && litryn_native_line_frame(d, stand, list[f].line) > use.at);
                TRY(litryn_vector_append(&t->displaced, &use, 1));
            }
            else if (line != SIZE_MAX)
            {
                TRY(litryn_vector_append(&t->lined, &use, 1));
            }
        }
    }
    if (t->lined.length > 1)
    {
        qsort(t->lined.data, t->lined.length, sizeof(figure_use), use_order);
    }
    if (t->displaced.length > 1)
    {
        qsort(t->displaced.data, t->displaced.length, sizeof(figure_use), use_order);
    }
    return LITRYN_OK;
}

/* One figure or object painted where layout placed it, once, its records before the stream's
 * line. */
static litryn_result paint_use(paint_stream *t, figure_use *use)
{
#if LITRYN_NATIVE_RASTER
    const child *owner = &((const child *)t->s->children.data)[use->story];
    const litryn_native_figure *figure =
        (const litryn_native_figure *)owner->owner->figures.data + use->figure;
    const litryn_glyph_geometry_line line = figure_line(figure, &owner->display);
    use->painted = true;
    t->figure = true;
    t->figure_line = use->line;
    t->in_text = figure->in_text;
    t->in_text_logical = figure->logical;
    /* A figure's ordinal counts the story's figures alone, as the editor's do; an anchored visual
     * has none. */
    const litryn_result painted =
        figure_paint(t, figure, &line, use->story, figure_host(owner, figure),
                     figure->anchored ? SIZE_MAX : figure->ordinal, use->figure);
    t->figure = t->in_text = false;
    return painted;
#else
    (void)t;
    (void)use;
    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
}

/* The figures and objects standing in scene lines [from, to) that are not painted yet, each before
 * its line. collect_figures passes the count of records sorted before it began, so a shaded group
 * in an artwork set there finds the scopes around its place (figure_scopes); shade_figures, which
 * paints inside the open group itself, passes none. */
static litryn_result lines_figures(paint_stream *t, size_t from, size_t to, size_t sorted)
{
    litryn_native_scene *s = t->s;
    const child *children = s->children.data;
    figure_use *uses = t->lined.data;
    size_t at = 0;
    for (size_t k = first_use(&t->lined, from); k < t->lined.length && uses[k].at < to; ++k)
    {
        if (uses[k].painted)
        {
            continue;
        }
        const litryn_native_scene_run *run =
            litryn_native_scene_run_at(s->runs.data, s->runs.length, uses[k].at, &at);
        if (t->page != run->page)
        {
            t->page = run->page;
            t->masks = page_masks(s, run->page, sorted);
        }
        t->before = uses[k].at;
        t->non_printing = run->non_printing;
        t->figure_map = litryn_affine_identity();
        t->figure_masked = false;
        const litryn_native_figure *list = children[uses[k].story].owner->figures.data;
        if (sorted && list[uses[k].figure].artwork)
        {
            TRY(figure_scopes(t, t->page, t->before, sorted));
        }
        TRY(paint_use(t, &uses[k]));
    }
    return LITRYN_OK;
}

/* Whether a figure or object stands in frame `frame` whose line is in another. */
static bool holds_displaced(const paint_stream *t, size_t frame)
{
    const size_t k = first_use(&t->displaced, frame);
    return k < t->displaced.length && ((const figure_use *)t->displaced.data)[k].at == frame;
}

/* Those, painted inside the frame's scope now that the stream stands before its lines or, `after`,
 * past them. */
static litryn_result paint_displaced(paint_stream *t, size_t frame, bool after)
{
    figure_use *uses = t->displaced.data;
    for (size_t k = first_use(&t->displaced, frame); k < t->displaced.length && uses[k].at == frame;
         ++k)
    {
        if (uses[k].after == after)
        {
            t->figure_map = litryn_affine_identity();
            t->figure_masked = false;
            TRY(paint_use(t, &uses[k]));
        }
    }
    return LITRYN_OK;
}

/* A mask's ordinal is its position in its page's stream, which a sort may have changed: each
 * MASK_OPEN's `source` holds its ordinal before the sort, less one, and each masked OPEN names that
 * ordinal; both are renumbered, page by page, as many masks as the page holds. */
static litryn_result mask_ordinals(litryn_native_scene *s)
{
    litryn_text_svg_graphic *all = s->graphics.data;
    litryn_vector ordinals;
    TRY(litryn_vector_init(&ordinals, s->allocator, sizeof(unsigned), _Alignof(unsigned)));
    litryn_result r = LITRYN_OK;
    for (size_t first = 0, end = 0; r == LITRYN_OK && first < s->graphics.length; first = end)
    {
        size_t need = 0;
        for (end = first; end < s->graphics.length && all[end].page == all[first].page; ++end)
        {
            const size_t source = all[end].source;
            need = all[end].op == LITRYN_TEXT_SVG_MASK_OPEN && source >= need ? source + 1 : need;
        }
        if (!need)
        {
            continue;
        }
        litryn_vector_clear(&ordinals);
        r = litryn_vector_reserve(&ordinals, need);
        if (r != LITRYN_OK)
        {
            break;
        }
        unsigned *ordinal = ordinals.data;
        memset(ordinal, 0, need * sizeof(*ordinal));
        unsigned next = 0;
        for (size_t i = first; r == LITRYN_OK && i < end; ++i)
        {
            if (all[i].op == LITRYN_TEXT_SVG_MASK_OPEN)
            {
                r = next < UINT_MAX && !ordinal[all[i].source] ? LITRYN_OK
                                                               : LITRYN_ERROR_INVALID_ARGUMENT;
                ordinal[all[i].source] = ++next;
            }
            else if (all[i].op == LITRYN_TEXT_SVG_OPEN && all[i].scope.mask)
            {
                r = all[i].scope.mask <= need && ordinal[all[i].scope.mask - 1]
                        ? LITRYN_OK
                        : LITRYN_ERROR_INVALID_ARGUMENT;
                all[i].scope.mask = r == LITRYN_OK ? ordinal[all[i].scope.mask - 1] : 0;
            }
        }
    }
    litryn_vector_destroy(&ordinals);
    return r;
}

/* A paint that is no written object's (a frame's box, a rule, a figure in text) holds a number of
 * its own from `written` to `next`; it is numbered after the written objects from the first one on
 * its page, in the page's final order, so that a page's paint says nothing of the pages before. */
static litryn_result paint_ordinals(litryn_native_scene *s, size_t written, size_t next)
{
    if (next == written)
    {
        return LITRYN_OK;
    }
    litryn_vector ordinals;
    TRY(litryn_vector_init(&ordinals, s->allocator, sizeof(size_t), _Alignof(size_t)));
    const litryn_result r = litryn_vector_reserve_exact(&ordinals, next - written);
    if (r == LITRYN_OK)
    {
        size_t *ordinal = ordinals.data;
        memset(ordinal, 0, (next - written) * sizeof(*ordinal));
        litryn_text_svg_graphic *all = s->graphics.data;
        size_t count = 0;
        for (size_t i = 0; i < s->graphics.length; ++i)
        {
            count = i && all[i].page == all[i - 1].page ? count : 0;
            if (all[i].op == LITRYN_TEXT_SVG_PAINT && all[i].source >= written)
            {
                size_t *own = &ordinal[all[i].source - written];
                *own = *own ? *own : ++count;
                all[i].source = written + *own - 1;
            }
        }
    }
    litryn_vector_destroy(&ordinals);
    return r;
}

#if LITRYN_NATIVE_RASTER
/* A table's header and footer rows painted again after a break (LANGUAGE §8,
 * litryn_native_table_repeat) paint their figures and objects again with their lines: each moved
 * as its line is, on the repeat's page, its records before the repeat's anchor line; one that
 * stands apart from its line stands by the written row only. Generated, as the line is, it takes no
 * figure number, caret or element. */
static litryn_result repeat_figures(paint_stream *t, size_t story, size_t sorted)
{
    litryn_native_scene *s = t->s;
    const child *owner = &((const child *)s->children.data)[story];
    const litryn_native_figure *list = owner->owner->figures.data;
    size_t at = 0;
    const size_t figures = owner->owner->figures.length;
    const litryn_native_table_repeat *repeats = owner->owner->table_repeats.data;
    for (size_t k = 0; k < owner->owner->table_repeats.length; ++k)
    {
        const litryn_native_table_repeat *r = &repeats[k];
        REQUIRE(r->line < owner->display.line_count && r->anchor < owner->display.line_count);
        size_t lo = 0;
        size_t hi = figures; /* In line order: the first on the repeated line. */
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (list[mid].line < r->line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (size_t f = lo; f < figures && list[f].line == r->line; ++f)
        {
            TRY(charge(s, 1));
            if (list[f].apart)
            {
                continue;
            }
            const size_t anchor = litryn_native_scene_shown_line(s, story, r->anchor);
            REQUIRE(anchor != SIZE_MAX);
            litryn_glyph_geometry_line line = litryn_text_display_line_at(&owner->display, r->line);
            line.block_start += r->block_offset;
            line.baseline += r->block_offset;
            line.block_end += r->block_offset;
            line.inline_origin += r->inline_offset;
            litryn_native_figure moved = list[f];
            moved.inline_start += r->inline_offset;
            /* A turned cell's: its box, its turn's place and its anchor all move alike. */
            moved.place[0] += r->inline_offset;
            moved.place[1] += r->block_offset;
            moved.anchor[0] += r->inline_offset;
            moved.anchor[1] += r->block_offset;
            t->page = litryn_text_stand_page(owner->stand, r->page);
            t->before = anchor;
            t->masks = page_masks(s, t->page, sorted);
            for (size_t g = sorted; g < s->graphics.length; ++g)
            {
                const litryn_text_svg_graphic *graphic =
                    (const litryn_text_svg_graphic *)s->graphics.data + g;
                t->masks += graphic->page == t->page && graphic->op == LITRYN_TEXT_SVG_MASK_OPEN;
            }
            t->figure_map = litryn_affine_identity();
            t->figure_masked = false;
            if (sorted && moved.artwork)
            {
                TRY(figure_scopes(t, t->page, anchor, sorted));
            }
            t->figure = true;
            t->figure_line = SIZE_MAX;
            t->non_printing =
                litryn_native_scene_run_at(s->runs.data, s->runs.length, anchor, &at)->non_printing;
            const litryn_result painted =
                figure_paint(t, &moved, &line, story,
                             litryn_native_line_frame(&owner->display, owner->stand, r->anchor),
                             SIZE_MAX, SIZE_MAX);
            t->figure = t->non_printing = false;
            TRY(painted);
        }
    }
    return LITRYN_OK;
}

/* Each story's repeated rows' figures (repeat_figures). */
static litryn_result collect_repeats(paint_stream *t, size_t sorted)
{
    const child *children = t->s->children.data;
    for (size_t i = 0; i < t->s->children.length; ++i)
    {
        const litryn_native_presentation *p = children[i].owner;
        TRY(p->table_repeats.length && p->figures.length ? repeat_figures(t, i, sorted)
                                                         : LITRYN_OK);
    }
    return LITRYN_OK;
}
#endif

/* Story-owned figures: each paints where layout placed its object's line, after whatever already
 * paints at that place, so its own records stay together and inside its frame's scope; those in a
 * shaded group's text were painted with it (shade_figures), and the displaced ones with the frame
 * they stand in (paint_displaced). */
static litryn_result collect_figures(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    const size_t sorted = s->graphics.length;
    t->page = SIZE_MAX; /* None of its figures yet (lines_figures). */
    TRY(lines_figures(t, 0, s->line_count, sorted));
#if LITRYN_NATIVE_RASTER
    TRY(collect_repeats(t, sorted));
#endif
    TRY(sort_records(s, 0, sorted));
    TRY(mask_ordinals(s));
    return paint_ordinals(s, t->model->graphic_count + t->model->image_count, t->next_source);
}

/* The ordered tree of every page, as paint: each group with an effect is one bracket around its
 * children, whose text lines are contiguous because they sort by paint position. */
static litryn_result paint_pages(paint_stream *t)
{
    litryn_native_scene *s = t->s;
    const litryn_publishing_view *model = t->model;
    const litryn_native_scene_run *runs = s->runs.data;
    for (size_t page = 0; page < model->page_count; ++page)
    {
        t->page = page;
        t->masks = 0;
        size_t last = 0;
        bool painted = false;

        struct
        {
            unsigned depth;
            size_t node;
        } open[LITRYN_PUBLISHING_GROUP_DEPTH];

        size_t open_count = 0;
#define ADVANCE() \
    while (t->run < s->runs.length) \
    { \
        TRY(charge(s, 1)); \
        const litryn_native_scene_run *f = &runs[t->run]; \
        if (f->page > page || (f->page == page && (!painted || f->paint > last))) \
        { \
            break; \
        } \
        t->before = f->first_line + f->count; \
        ++t->run; \
    }
        const litryn_publishing_page_view sheet = litryn_publishing_page_at(model->order, page);
        for (size_t row = 0; row < sheet.layer_count; ++row)
        {
            const litryn_publishing_layer local = litryn_publishing_layer_bind(
                model->sequences, &sheet, model->layer_rows[sheet.first_layer + row]);
            const litryn_publishing_layer *layer = &local;
            /* What closes belongs to the rows before, in their document layer. */
            while (open_count && layer->depth <= open[open_count - 1].depth)
            {
                ADVANCE();
                TRY(close_group(t, &model->nodes[open[open_count - 1].node]));
                --open_count;
            }
            t->non_printing = layer->non_printing;
            switch (layer->kind)
            {
                case LITRYN_PUBLISHING_LAYER_GROUP:
                {
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    if (group_has_scope(model, node))
                    {
                        REQUIRE(open_count < LITRYN_PUBLISHING_GROUP_DEPTH);
                        ADVANCE();
                        TRY(open_group(t, node, 0));
                        open[open_count].node = layer->node;
                        open[open_count++].depth = layer->depth;
                    }
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_INSTANCE:
                {
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    const litryn_publishing_placement *placed = &model->placements[layer->object];
                    ADVANCE();
                    if (group_has_scope(model, node))
                    {
                        REQUIRE(open_count < LITRYN_PUBLISHING_GROUP_DEPTH);
                        TRY(open_group(t, node, 0));
                        open[open_count].node = layer->node;
                        open[open_count++].depth = layer->depth;
                    }
                    TRY(paint_artwork_part(t, placed->artwork, 1, placed, layer->part));
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_GRAPHIC:
                {
                    const litryn_publishing_graphic *g = &model->graphics[layer->object];
                    ADVANCE();
                    TRY(leaf_open(t, &model->nodes[layer->node], 0));
                    TRY(paint_graphic(t, g, layer->object));
                    TRY(leaf_close(t, &model->nodes[layer->node]));
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_IMAGE:
                {
                    const litryn_publishing_image *g = &model->images[layer->object];
                    ADVANCE();
#if LITRYN_NATIVE_RASTER
                    TRY(leaf_open(t, &model->nodes[layer->node], 0));
                    const size_t first_paint = t->s->graphics.length;
                    TRY(paint_image(t, g, model->graphic_count + layer->object));
                    if (g->alt && !t->non_printing)
                    {
                        TRY(page_picture(t, g, first_paint));
                    }
                    TRY(leaf_close(t, &model->nodes[layer->node]));
#else
                    (void)g;
                    return LITRYN_ERROR_INVALID_ARGUMENT;
#endif
                    last = layer->paint;
                    painted = true;
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_FRAME:
                {
                    /* Its lines are those between the scope's two records, after its own paint
                     * (LANGUAGE §5): fill and stroke behind its text. */
                    const litryn_publishing_node *node = &model->nodes[layer->node];
                    const litryn_publishing_frame_view holder =
                        litryn_publishing_frame_at(model->order, layer->object);
                    const litryn_publishing_frame *frame = holder.definition;
                    const bool scoped = group_has_scope(model, node);
                    const bool moved = holds_displaced(t, layer->object);
                    if (scoped || frame->paint_box || holder.rule_box || t->boxes || moved)
                    {
                        ADVANCE();
                    }
                    if (scoped)
                    {
                        TRY(open_group(t, node, 0));
                    }
                    t->frame = layer->paint + 1;
                    TRY(paint_frame_box(t, frame->paint_box, frame->lengths));
                    TRY(paint_frame_rules(t, holder));
                    TRY(paint_paragraph_boxes(t, page, layer->paint));
                    t->frame = 0;
                    TRY(paint_displaced(t, layer->object, false));
                    last = layer->paint;
                    painted = true;
                    if (scoped || moved)
                    {
                        ADVANCE();
                    }
                    TRY(paint_displaced(t, layer->object, true));
                    TRY(scoped ? close_group(t, &model->nodes[layer->node]) : LITRYN_OK);
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_REGION:
                {
                    /* A region paints exactly as a frame does, its own fields included. */
                    const bool scoped = layer->node != SIZE_MAX &&
                                        group_has_scope(model, &model->nodes[layer->node]);
                    const litryn_publishing_frame_view region =
                        litryn_publishing_frame_at(model->order, layer->object);
                    const bool moved = holds_displaced(t, layer->object);
                    if (scoped || t->boxes || region.rule_box || moved)
                    {
                        ADVANCE();
                    }
                    if (scoped)
                    {
                        TRY(open_group(t, &model->nodes[layer->node], 0));
                    }
                    t->frame = layer->paint + 1;
                    TRY(paint_frame_rules(t, region));
                    TRY(paint_paragraph_boxes(t, page, layer->paint));
                    t->frame = 0;
                    TRY(paint_displaced(t, layer->object, false));
                    last = layer->paint;
                    painted = true;
                    if (scoped || moved)
                    {
                        ADVANCE();
                    }
                    TRY(paint_displaced(t, layer->object, true));
                    TRY(scoped ? close_group(t, &model->nodes[layer->node]) : LITRYN_OK);
                    break;
                }
                case LITRYN_PUBLISHING_LAYER_ITEM:
                {
                    /* Its frame's own scope and those of the groups around it in its artwork wrap
                     * its text as they wrap the artwork's graphics, inside the use's own scope;
                     * written in text, inside the use's place in its line
                     * (litryn_publishing_instance.in_text). */
                    size_t chain[LITRYN_PUBLISHING_GROUP_DEPTH];
                    size_t count = 0;
                    const litryn_publishing_copy copy =
                        litryn_publishing_copy_at(model->order, layer->object);
                    const litryn_publishing_instance *item = copy.text;
                    const size_t text = item->resolved.node;
                    for (size_t at = text; at < model->node_count; at = model->nodes[at].parent)
                    {
                        if (group_has_scope(model, &model->nodes[at]))
                        {
                            REQUIRE(count < LITRYN_PUBLISHING_GROUP_DEPTH);
                            chain[count++] = at;
                        }
                    }
                    const bool moved = holds_displaced(t, copy.frame);
                    if (count || item->in_text || t->boxes || moved)
                    {
                        ADVANCE();
                    }
                    if (item->in_text)
                    {
                        const litryn_text_svg_scope placed = {.matrix = item->matrix,
                                                              .opacity = LITRYN_AFFINE_ONE};
                        TRY(stream_op(t, LITRYN_TEXT_SVG_OPEN, &placed));
                    }
                    for (size_t k = count; k--;)
                    {
                        TRY(open_group(t, &model->nodes[chain[k]], 0));
                    }
                    t->frame = layer->paint + 1;
                    TRY(paint_paragraph_boxes(t, page, layer->paint));
                    t->frame = 0;
                    TRY(paint_displaced(t, copy.frame, false));
                    last = layer->paint;
                    painted = true;
                    if (count || item->in_text || moved)
                    {
                        ADVANCE();
                    }
                    TRY(paint_displaced(t, copy.frame, true));
                    for (size_t k = 0; k < count; ++k)
                    {
                        TRY(close_group(t, &model->nodes[chain[k]]));
                    }
                    TRY(item->in_text ? stream_op(t, LITRYN_TEXT_SVG_CLOSE, NULL) : LITRYN_OK);
                    break;
                }
            }
        }
        while (open_count)
        {
            ADVANCE();
            TRY(close_group(t, &model->nodes[open[open_count - 1].node]));
            --open_count;
        }
#undef ADVANCE
        /* Every line of this page precedes the next page's records. */
        for (; t->run < s->runs.length && runs[t->run].page <= page; ++t->run)
        {
            t->before = runs[t->run].first_line + runs[t->run].count;
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_native_scene_collect_graphics(litryn_native_scene *s,
                                                   const litryn_publishing *publishing,
                                                   const litryn_publishing_view *model,
                                                   litryn_raster_image *const *resources,
                                                   size_t resource_count)
{
#if !LITRYN_NATIVE_RASTER
    (void)resources;
    (void)resource_count;
    REQUIRE(!model->image_count);
#else
    TRY(litryn_vector_reserve(&s->images, model->image_count));
#endif
    TRY(collect_text_places(s, model));
    TRY(collect_anchor_wraps(s, publishing, model));
    /* Reserved at once and never grown, so every record may point into it. */
    TRY(litryn_vector_append(&s->paths, model->path_segments, model->path_segment_count));
    /* A record for each drawn object, as a page of shapes and pictures needs: no doubling for
     * those, and an artwork used more than once, or groups, grow it as usual. */
    TRY(litryn_vector_reserve_exact(&s->graphics, s->graphics.length + model->graphic_count +
                                                      model->image_count));
    const child *children = s->children.data;
    paint_stream t = {.s = s,
                      .model = model,
                      .publishing = publishing,
                      .resources = resources,
                      .resource_count = resource_count,
                      .paths = s->paths.data,
                      .stops = model->stops,
                      .next_source = model->graphic_count + model->image_count};
    for (size_t i = 0; i < s->children.length; ++i)
    {
        t.boxes |= children[i].owner &&
                   (children[i].owner->box_runs.length || children[i].owner->table_parts.length);
    }
    TRY(litryn_vector_init(&t.lined, s->allocator, sizeof(figure_use), _Alignof(figure_use)));
    litryn_result r =
        litryn_vector_init(&t.displaced, s->allocator, sizeof(figure_use), _Alignof(figure_use));
    r = r == LITRYN_OK ? figure_uses(&t) : r;
    r = r == LITRYN_OK ? paint_pages(&t) : r;
    r = r == LITRYN_OK ? collect_figures(&t) : r;
    litryn_vector_destroy(&t.lined);
    litryn_vector_destroy(&t.displaced);
    return r;
}
