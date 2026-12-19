#include "text_svg.h"
#include "effect_raster.h"
#include "font_opentype_internal.h"
#include "text_svg_internal.h"
#include "turn_map.h"
#include <hb-ot.h>
#include <hb.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

litryn_result litryn_text_svg_append(writer *w, const char *s, size_t n)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    /* A generated PDF stream being staged (body, deflated) is bounded by storage alone: output
     * is judged on what is written into it. */
    const size_t cap = w->staging ? SIZE_MAX : w->limits.output_bytes;
    if (w->taken > cap || n > cap - w->taken - w->bytes.length)
    {
        return w->status = LITRYN_ERROR_LIMIT;
    }
    size_t need = w->bytes.length + n;
    if (need > w->bytes.capacity)
    {
        size_t capacity = w->bytes.capacity ? w->bytes.capacity : (cap < 256 ? cap : 256);
        while (capacity < need)
        {
            if (capacity > cap / 2)
            {
                capacity = cap;
                break;
            }
            capacity *= 2;
        }
        if (w->temporary_bytes > w->limits.storage_bytes ||
            w->bytes.capacity > w->limits.storage_bytes - w->temporary_bytes ||
            capacity > w->limits.storage_bytes - w->temporary_bytes - w->bytes.capacity)
        {
            return w->status = LITRYN_ERROR_LIMIT;
        }
        size_t peak = w->temporary_bytes + w->bytes.capacity + capacity;
        if (peak > w->work.peak_bytes)
        {
            w->work.peak_bytes = peak;
        }
        void *p = NULL;
        w->status = litryn_allocate(w->bytes.allocator, capacity, 1, &p);
        if (w->status != LITRYN_OK)
        {
            return w->status;
        }
        if (w->bytes.length)
        {
            memcpy(p, w->bytes.data, w->bytes.length);
        }
        litryn_deallocate(w->bytes.allocator, w->bytes.data, w->bytes.capacity, 1);
        w->bytes.data = p;
        w->bytes.capacity = capacity;
    }
    if (n)
    {
        memcpy((unsigned char *)w->bytes.data + w->bytes.length, s, n);
    }
    w->bytes.length = need;
    return LITRYN_OK;
}

/* SVG outline names derive from face and glyph, not first use, so a glyph first
 * used earlier in the document cannot renumber later pages' references. */
static litryn_result glyph_name(writer *w, const entry *e)
{
    TRY(integer(w, (litryn_font_face_id(e->face) << 32) | e->glyph));
    /* A variable face's instance (font_resources.h) after its face and glyph. */
    if (litryn_font_face_instance(e->face))
    {
        TRY(literal(w, "v"));
        TRY(integer(w, litryn_font_face_instance(e->face)));
    }
    return LITRYN_OK;
}

/* Both intermediate magnitudes are < 2^50, so binary64 round-to-nearest
 * contributes at most 1/16 each in scaled units. Truncation after adding 1/2
 * contributes at most 1/2: total <= 5/8 nanounit, not exact decimal rounding.
 * This downstream approximation never feeds a native layout decision. */
litryn_result litryn_text_svg_format_number(double n, litryn_text_svg_decimal *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!isfinite(n) || n < -1000000 || n > 1000000)
    {
        return LITRYN_ERROR_LIMIT;
    }
    bool negative = n < 0;
    double magnitude = negative ? -n : n;
    litryn_u64 fixed = (litryn_u64)(magnitude * 1000000000.0 + 0.5);
    /* Digits written directly: this runs for every coordinate of every page, and a formatted
     * print cost more than the rest of paint. Same bytes as "%s%llu.%09llu". */
    char digits[20];
    size_t begin = sizeof(digits);
    litryn_u64 whole = fixed / UINT64_C(1000000000);
    litryn_u64 fraction = fixed % UINT64_C(1000000000);
    for (int i = 0; i < 9; ++i)
    {
        digits[--begin] = (char)('0' + fraction % 10);
        fraction /= 10;
    }
    digits[--begin] = '.';
    do
    {
        digits[--begin] = (char)('0' + whole % 10);
        whole /= 10;
    } while (whole);
    if (negative && fixed)
    {
        digits[--begin] = '-';
    }
    litryn_text_svg_decimal result = {0};
    const size_t count = sizeof(digits) - begin;
    if (count >= sizeof(result.bytes))
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(result.bytes, digits + begin, count);
    result.length = count;
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_number(double n, litryn_text_svg_decimal *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_svg_decimal result;
    TRY(litryn_text_svg_format_number(n, &result));
    size_t length = result.length;
    while (result.bytes[length - 1] == '0')
    {
        --length;
    }
    length -= result.bytes[length - 1] == '.';
    result.length = pdf_short(result.bytes, length);
    result.bytes[result.length] = '\0';
    *out = result;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_transform(const litryn_text_draw *draw,
                                        const litryn_text_draw_style *style, double out[6])
{
    if (!draw || !style || !out || !style->units_per_em || style->materialized_size < 0 ||
        !draw->geometry.horizontal_scale_numerator || !draw->geometry.horizontal_scale_denominator)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_glyph_geometry_glyph *g = &draw->geometry;
    const double sy = (double)style->materialized_size / 4294967296.0 / style->units_per_em;
    const double sx =
        sy * (double)g->horizontal_scale_numerator / (double)g->horizontal_scale_denominator;
    /* A turned glyph stands in its axes, the images (a, b) of its inline
     * axis and (c, d) of its block axis: matrix(sx a, sx b, -sy c, -sy d, e, f), its outline's y
     * up; a rotation to t is matrix(sx tx, sx ty, sy ty, -sy tx, e, f). Upright: (1, 0, 0, 1).
     * -c is negated whole first, so a rotation's third entry is sy ty to the bit. A leaning glyph
     * (LANGUAGE §6) stands in its lean's axes, times its turn's (litryn_text_draw_style_matrix).
     */
    int64_t axes[4];
    litryn_result mapped = LITRYN_OK;
    const bool turned = litryn_text_draw_style_matrix(style, axes, &mapped);
    if (mapped != LITRYN_OK)
    {
        return mapped;
    }
    const double a = turned ? (double)axes[0] / 4294967296.0 : 1;
    const double b = turned ? (double)axes[1] / 4294967296.0 : 0;
    const double c = turned ? (double)(-axes[2]) / 4294967296.0 : 0;
    const double d = turned ? (double)axes[3] / 4294967296.0 : 1;
    const double values[6] = {turned ? sx * a : sx,
                              turned ? sx * b : 0,
                              turned ? sy * c : 0,
                              turned ? -sy * d : -sy,
                              (double)g->inline_origin / 4294967296.0,
                              (double)g->block_origin / 4294967296.0};
    for (size_t i = 0; i < 6; ++i)
    {
        if (!isfinite(values[i]) || values[i] < -1000000 || values[i] > 1000000)
        {
            return LITRYN_ERROR_LIMIT;
        }
    }
    memcpy(out, values, sizeof(values));
    return LITRYN_OK;
}

static litryn_result image_base64(writer *w, const unsigned char *bytes, size_t count)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char output[512];
    size_t used = 0;
    size_t cursor = 0;
    while (cursor < count)
    {
        const size_t n = count - cursor < 3 ? count - cursor : 3;
        const unsigned value = ((unsigned)bytes[cursor] << 16) |
                               (n > 1 ? (unsigned)bytes[cursor + 1] << 8 : 0) |
                               (n > 2 ? bytes[cursor + 2] : 0);
        output[used++] = alphabet[(value >> 18) & 63];
        output[used++] = alphabet[(value >> 12) & 63];
        output[used++] = n > 1 ? alphabet[(value >> 6) & 63] : '=';
        output[used++] = n > 2 ? alphabet[value & 63] : '=';
        cursor += n;
        if (used == sizeof(output) || cursor == count)
        {
            TRY(litryn_text_svg_append(w, output, used));
            used = 0;
        }
    }
    return LITRYN_OK;
}

static litryn_result ordinal_id(writer *w, const char *prefix, size_t page, size_t ordinal);

/* A gradient's geometry spanning a box, in the box's own units: a linear one from side to side
 * along its angle (counter-clockwise from pointing right, with y pointing down), so the box's
 * corners lie between them; a radial one a circle from the centre to the corners, its radii
 * (r, 0) and (0, r) (litryn_text_svg_gradient.geometry). */
static void span_geometry(const litryn_text_svg_gradient *gradient, double left, double top,
                          double right, double bottom, double out[6])
{
    const double cx = (left + right) / 2, cy = (top + bottom) / 2;
    const double width = right - left, height = bottom - top;
    out[4] = out[5] = 0;
    if (gradient->radial)
    {
        out[0] = cx;
        out[1] = cy;
        out[2] = out[5] = sqrt(width * width + height * height) / 2;
        out[3] = 0;
        return;
    }
    const double turn = (gradient->angle_negative ? -1.0 : 1.0) *
                        (double)gradient->angle_numerator / (double)gradient->angle_denominator *
                        3.14159265358979323846 / 180.0;
    const double dx = cos(turn), dy = -sin(turn);
    const double half = (fabs(width * dx) + fabs(height * dy)) / 2;
    out[0] = cx - dx * half;
    out[1] = cy - dy * half;
    out[2] = cx + dx * half;
    out[3] = cy + dy * half;
}

/* A graphic's gradient geometry in the page's inches: a linear one's start and end; a radial
 * one's centre and the images of its unit circle's radii (litryn_text_svg_gradient.geometry). */
void litryn_text_svg_gradient_geometry(const litryn_text_svg_graphic *g, double out[6])
{
    /* A shape's path is translated by left and top: its box is its own bounds, so translated. */
    int64_t box[4] = {0, 0, g->right - g->left, g->bottom - g->top};
    if (g->path && !litryn_path_bounds(g->path, g->path_count, box))
    {
        box[0] = box[1] = 0;
    }
    if (g->gradient.placed)
    {
        for (size_t k = 0; k < 6; ++k)
        {
            /* A linear one's two points and a radial one's centre are positions; its radii,
             * and a linear one's unused last two, are not moved. */
            const bool position = k < (g->gradient.radial ? 2u : 4u);
            out[k] = (double)(g->gradient.geometry[k] + (!position ? 0
                                                         : k % 2   ? g->top
                                                                   : g->left)) /
                     4294967296.0;
        }
        return;
    }
    span_geometry(&g->gradient, (double)(g->left + box[0]) / 4294967296.0,
                  (double)(g->top + box[1]) / 4294967296.0,
                  (double)(g->left + box[2]) / 4294967296.0,
                  (double)(g->top + box[3]) / 4294967296.0, out);
}

void litryn_text_svg_gradient_span(litryn_text_svg_gradient *gradient, const int64_t box[4],
                                   int64_t left, int64_t top)
{
    if (!gradient || !box || gradient->placed)
    {
        return;
    }
    double out[6];
    span_geometry(gradient, (double)box[0] / 4294967296.0, (double)box[1] / 4294967296.0,
                  (double)box[2] / 4294967296.0, (double)box[3] / 4294967296.0, out);
    gradient->placed = true;
    for (size_t k = 0; k < 6; ++k)
    {
        const bool position = k < (gradient->radial ? 2u : 4u);
        const int64_t origin = !position ? 0 : k % 2 ? top : left;
        gradient->geometry[k] = (int64_t)llround(out[k] * 4294967296.0) - origin;
    }
}

/* A stroke's gradient spans the box its line paints (LANGUAGE §5), as text_svg.h says. */
void litryn_text_svg_stroke_span(litryn_text_svg_graphic *stroke)
{
    if (!stroke || !stroke->gradient.count || stroke->gradient.placed)
    {
        return;
    }
    int64_t box[4] = {0, 0, stroke->right - stroke->left, stroke->bottom - stroke->top};
    int64_t grow[2] = {0, 0};
    if (stroke->line)
    {
        box[0] = stroke->left < stroke->right ? stroke->left : stroke->right;
        box[1] = stroke->top < stroke->bottom ? stroke->top : stroke->bottom;
        box[2] = stroke->left < stroke->right ? stroke->right : stroke->left;
        box[3] = stroke->top < stroke->bottom ? stroke->bottom : stroke->top;
        /* Its direction's shares across and down: exact for a level or an upright line. */
        const double dx = (double)(stroke->right - stroke->left),
                     dy = (double)(stroke->bottom - stroke->top);
        const double length = sqrt(dx * dx + dy * dy);
        const double along[2] = {length > 0 ? fabs(dx) / length : 0,
                                 length > 0 ? fabs(dy) / length : 0};
        const double half = (double)stroke->stroke / 2;
        for (size_t k = 0; k < 2; ++k)
        {
            const double across = along[1 - k]; /* The normal's share on this axis. */
            grow[k] = stroke->cap == 1   ? stroke->stroke / 2
                      : stroke->cap == 2 ? (int64_t)llround((across + along[k]) * half)
                                         : (int64_t)llround(across * half);
        }
    }
    else
    {
        const litryn_path_segment *path = stroke->path ? stroke->path : stroke->outline;
        if (!litryn_path_bounds(path, stroke->path ? stroke->path_count : stroke->outline_count,
                                box))
        {
            box[0] = box[1] = 0;
            box[2] = stroke->right - stroke->left;
            box[3] = stroke->bottom - stroke->top;
        }
        box[0] += stroke->left;
        box[1] += stroke->top;
        box[2] += stroke->left;
        box[3] += stroke->top;
        grow[0] = grow[1] = stroke->align == 1   ? 0
                            : stroke->align == 2 ? stroke->stroke
                                                 : stroke->stroke / 2;
    }
    box[0] -= grow[0];
    box[1] -= grow[1];
    box[2] += grow[0];
    box[3] += grow[1];
    litryn_text_svg_gradient_span(&stroke->gradient, box, stroke->left, stroke->top);
}

static litryn_result svg_ink(writer *w, const litryn_ink *ink, bool overprint);

/* `<defs>` holding the gradient a shape's fill names, `litryn-gradient-PAGE-N`. */
static litryn_result svg_gradient(writer *w, const litryn_text_svg_graphic *g)
{
    double geometry[6];
    litryn_text_svg_gradient_geometry(g, geometry);
    litryn_text_svg_decimal values[6];
    for (size_t i = 0; i < 6; ++i)
    {
        TRY(litryn_text_svg_format_number(geometry[i], &values[i]));
    }
    static const char *const linear[] = {" x1=\"", "\" y1=\"", "\" x2=\"", "\" y2=\""};
    static const char *const radial[] = {" cx=\"", "\" cy=\"", "\" r=\""};
    TRY(literal(w, g->gradient.radial ? "<defs><radialGradient id=\""
                                      : "<defs><linearGradient id=\""));
    TRY(ordinal_id(w, "litryn-gradient-", g->page, ++w->gradient_ordinal));
    TRY(literal(w, "\" gradientUnits=\"userSpaceOnUse\""));
    if (g->gradient.radial && !radial_round(geometry))
    {
        /* An ellipse: the unit circle at the origin, mapped by its radii and centre. */
        litryn_text_svg_decimal unit[2];
        TRY(litryn_text_svg_format_number(0, &unit[0]));
        TRY(litryn_text_svg_format_number(1, &unit[1]));
        static const char *const circle[] = {" cx=\"", "\" cy=\"", "\" r=\""};
        for (size_t i = 0; i < 3; ++i)
        {
            TRY(literal(w, circle[i]));
            TRY(litryn_text_svg_append(w, unit[i == 2].bytes, unit[i == 2].length));
        }
        TRY(literal(w, "\" gradientTransform=\"matrix("));
        static const size_t order[6] = {2, 3, 4, 5, 0, 1};
        for (size_t i = 0; i < 6; ++i)
        {
            TRY(literal(w, i ? " " : ""));
            TRY(litryn_text_svg_append(w, values[order[i]].bytes, values[order[i]].length));
        }
        TRY(literal(w, ")"));
    }
    else
    {
        for (size_t i = 0; i < (g->gradient.radial ? 3u : 4u); ++i)
        {
            TRY(literal(w, g->gradient.radial ? radial[i] : linear[i]));
            TRY(litryn_text_svg_append(w, values[i].bytes, values[i].length));
        }
    }
    TRY(literal(w, "\">"));
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < g->gradient.count; ++i)
    {
        litryn_text_svg_decimal offset;
        TRY(litryn_text_svg_format_number(gradient_at(&g->gradient, i), &offset));
        TRY(literal(w, "<stop offset=\""));
        TRY(litryn_text_svg_append(w, offset.bytes, offset.length));
        TRY(literal(w, "\" stop-color=\"#"));
        for (size_t c = 0; c < 3; ++c)
        {
            const unsigned channel = stop_channel(&g->gradient.stops[i], c);
            const char pair[] = {hex[channel >> 4], hex[channel & 15]};
            TRY(litryn_text_svg_append(w, pair, 2));
        }
        TRY(literal(w, "\""));
        TRY(svg_ink(w, &g->gradient.stops[i].ink, false));
        TRY(literal(w, "/>"));
    }
    return literal(w, g->gradient.radial ? "</radialGradient></defs>" : "</linearGradient></defs>");
}

/* The fill a shape names: its gradient, just written, or its colour. */
static litryn_result shape_fill(writer *w, const litryn_text_svg_graphic *g)
{
    if (g->gradient.count)
    {
        TRY(literal(w, "url(#"));
        TRY(ordinal_id(w, "litryn-gradient-", g->page, w->gradient_ordinal));
        return literal(w, ")");
    }
    static const char hex[] = "0123456789abcdef";
    TRY(literal(w, "#"));
    for (size_t i = 0; i < 3; ++i)
    {
        const char pair[] = {hex[g->rgb[i] >> 4], hex[g->rgb[i] & 15]};
        TRY(litryn_text_svg_append(w, pair, 2));
    }
    return LITRYN_OK;
}

/* A placed PDF page in SVG, which renders no PDF: its box, crossed, with the file's name, the
 * page, and the notice that the page paints in PDF output only, as an SVG image of its own (so
 * it is where an image is for everything that finds one), in the image's own units. */
static litryn_result pdf_placeholder(writer *w, const litryn_text_svg_image *im, double width,
                                     double height)
{
    const double least = width < height ? width : height;
    const size_t named = strlen(im->name);
    /* Glyphs of a sans-serif face are about 0.6 of an em wide: each line fits its width. */
    double title = least / 10;
    const double title_fit = width / ((double)(named + 9) * 0.6);
    title = title < title_fit ? title : title_fit;
    double notice = title * 0.6;
    const double notice_fit = width / (41 * 0.55);
    notice = notice < notice_fit ? notice : notice_fit;
    const double values[] = {width,
                             height,
                             least / 150,
                             width / 2,
                             height / 2 - title * 0.2,
                             title,
                             height / 2 + title * 0.2 + notice * 1.2,
                             notice};
    litryn_text_svg_decimal d[8];
    for (size_t i = 0; i < 8; ++i)
    {
        TRY(litryn_text_svg_format_number(values[i], &d[i]));
    }
    char text[1600];
    const int n =
        snprintf(text, sizeof(text),
                 "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %s %s\" "
                 "preserveAspectRatio=\"none\"><rect width=\"%s\" height=\"%s\" fill=\"#f2efe8\" "
                 "stroke=\"#8c8577\" stroke-width=\"%s\"/><path d=\"M0 0L%s %sM%s 0L0 %s\" "
                 "stroke=\"#cfc9bc\" stroke-width=\"%s\"/><text x=\"%s\" y=\"%s\" "
                 "font-family=\"sans-serif\" font-size=\"%s\" text-anchor=\"middle\" "
                 "fill=\"#3d3a33\">%s, page %u</text><text x=\"%s\" y=\"%s\" "
                 "font-family=\"sans-serif\" font-size=\"%s\" text-anchor=\"middle\" "
                 "fill=\"#3d3a33\">placed PDF pages paint in PDF output only</text></svg>",
                 d[0].bytes, d[1].bytes, d[0].bytes, d[1].bytes, d[2].bytes, d[0].bytes, d[1].bytes,
                 d[0].bytes, d[1].bytes, d[2].bytes, d[3].bytes, d[4].bytes, d[5].bytes, im->name,
                 im->pdf_page, d[3].bytes, d[6].bytes, d[7].bytes);
    if (n < 0 || (size_t)n >= sizeof(text))
    {
        return LITRYN_ERROR_LIMIT;
    }
    return image_base64(w, (const unsigned char *)text, (size_t)n);
}

/* EXIF's orientations as maps of the unit square, the stored pixels (s right, t down, as SVG
 * draws an image) onto the picture as shown: x = a s + c t + e, y = b s + d t + f. */
static const signed char orientation_map[9][6] = {
    {1, 0, 0, 1, 0, 0},   {1, 0, 0, 1, 0, 0},   {-1, 0, 0, 1, 1, 0},
    {-1, 0, 0, -1, 1, 1}, {1, 0, 0, -1, 0, 1},  {0, 1, 1, 0, 0, 0},
    {0, 1, -1, 0, 1, 0},  {0, -1, -1, 0, 1, 1}, {0, -1, 1, 0, 0, 1}};

/* An image turned by orientation `o` (2 to 8) into its rectangle (left, top, width, height in
 * layout units): drawn at the stored pixels' shape (the rectangle's sides swapped for 5 to 8),
 * mapped by an exact matrix of quarter turns and mirrors. */
static litryn_result svg_oriented_image(writer *w, const litryn_layout_unit box[4], unsigned o)
{
    const signed char *m = orientation_map[o];
    const litryn_layout_unit across = o >= 5 ? box[3] : box[2];
    const litryn_layout_unit down = o >= 5 ? box[2] : box[3];
    const litryn_layout_unit values[] = {
        across, down, m[0], m[1], m[2], m[3], box[0] + m[4] * box[2], box[1] + m[5] * box[3]};
    TRY(literal(w, " x=\"0.000000000\" y=\"0.000000000\" width=\""));
    for (size_t i = 0; i < 8; ++i)
    {
        litryn_text_svg_decimal text;
        const double value = i >= 2 && i < 6 ? (double)values[i] : (double)values[i] / 4294967296.0;
        TRY(litryn_text_svg_format_number(value, &text));
        TRY(litryn_text_svg_append(w, text.bytes, text.length));
        TRY(literal(w, i == 0   ? "\" height=\""
                       : i == 1 ? "\" transform=\"matrix("
                       : i == 7 ? ")\""
                                : " "));
    }
    return LITRYN_OK;
}

/* What SVG embeds of a file's picture: a JPEG's or PNG's own bytes, a TIFF's preview PNG. */
static litryn_result image_href(writer *w, const litryn_text_svg_image *im)
{
    TRY(literal(w, im->format == LITRYN_TEXT_SVG_JPEG ? "data:image/jpeg;base64,"
                                                      : "data:image/png;base64,"));
    return im->format == LITRYN_TEXT_SVG_TIFF ? image_base64(w, im->preview, im->preview_bytes)
                                              : image_base64(w, im->encoded, im->bytes);
}

/* A picture from a file, a JPEG's, a PNG's or a TIFF's (not an effect's pixels): with
 * image_refer, defined once by its digest and placed by <use>. */
static bool image_referred(const writer *w, const litryn_text_svg_image *im)
{
    return w->image_refer && !im->interpolate && im->encoded && im->width && im->height &&
           pixel_file(im);
}

static litryn_result image_id(writer *w, const unsigned char digest[32])
{
    static const char hex[] = "0123456789abcdef";
    TRY(literal(w, "litryn-image-"));
    for (size_t i = 0; i < 32; ++i)
    {
        const char pair[] = {hex[digest[i] >> 4], hex[digest[i] & 15]};
        TRY(litryn_text_svg_append(w, pair, 2));
    }
    return LITRYN_OK;
}

static litryn_result raster(writer *w, const litryn_text_svg_graphic *g)
{
    const litryn_text_svg_image *im = &g->image;
    const litryn_layout_unit values[] = {
        im->clip[0],  im->clip[1],  im->clip[2] - im->clip[0],   im->clip[3] - im->clip[1],
        im->image[0], im->image[1], im->image[2] - im->image[0], im->image[3] - im->image[1]};
    litryn_text_svg_decimal coordinates[8];
    for (size_t i = 0; i < 8; ++i)
    {
        TRY(litryn_text_svg_format_number((double)values[i] / 4294967296.0, &coordinates[i]));
        if ((i == 2 || i == 3 || i == 6 || i == 7) && !strcmp(coordinates[i].bytes, "0.000000000"))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    TRY(literal(w, "<svg data-image=\"1 "));
    TRY(integer(w, g->source));
    TRY(literal(w, " "));
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i)
    {
        const char pair[] = {hex[im->digest[i] >> 4], hex[im->digest[i] & 15]};
        TRY(litryn_text_svg_append(w, pair, 2));
    }
    const litryn_layout_unit frame[] = {g->left, g->top, g->right, g->bottom};
    for (size_t part = 0; part < 3; ++part)
    {
        const litryn_layout_unit *box = part == 0 ? frame : part == 1 ? im->clip : im->image;
        for (size_t i = 0; i < 4; ++i)
        {
            TRY(literal(w, " "));
            TRY(signed_integer(w, box[i]));
        }
    }
    TRY(literal(w, "\""));
    static const char *const attributes[] = {" x=\"", " y=\"", " width=\"", " height=\""};
    for (size_t i = 0; i < 4; ++i)
    {
        TRY(literal(w, attributes[i]));
        TRY(litryn_text_svg_append(w, coordinates[i].bytes, coordinates[i].length));
        TRY(literal(w, "\""));
    }
    TRY(literal(w, " viewBox=\""));
    for (size_t i = 0; i < 4; ++i)
    {
        if (i)
        {
            TRY(literal(w, " "));
        }
        TRY(litryn_text_svg_append(w, coordinates[i].bytes, coordinates[i].length));
    }
    const bool refer = image_referred(w, im);
    TRY(literal(w, refer ? "\" overflow=\"hidden\" pointer-events=\"none\"><use"
                         : "\" overflow=\"hidden\" pointer-events=\"none\"><image"));
    const bool raster = pixel_file(im);
    const unsigned o = raster && im->colour.orientation ? im->colour.orientation : 1;
    if (o == 1)
    {
        for (size_t i = 0; i < 4; ++i)
        {
            TRY(literal(w, attributes[i]));
            TRY(litryn_text_svg_append(w, coordinates[i + 4].bytes, coordinates[i + 4].length));
            TRY(literal(w, "\""));
        }
    }
    else
    {
        TRY(svg_oriented_image(w, values + 4, o));
    }
    if (refer)
    {
        /* Its symbol's viewBox is the stored pixels, which fill this box as the image would. */
        TRY(literal(w, " href=\"#"));
        TRY(image_id(w, im->digest));
        TRY(literal(w, "\"/></svg>"));
        ++w->work.graphics;
        return LITRYN_OK;
    }
    if (raster)
    {
        /* The engine applies the orientation; a browser reading it again would turn it twice. */
        TRY(literal(w, " style=\"image-orientation:none\""));
    }
    if (im->format == LITRYN_TEXT_SVG_PDF)
    {
        TRY(literal(w, " preserveAspectRatio=\"none\" href=\"data:image/svg+xml;base64,"));
        TRY(pdf_placeholder(w, im, (double)values[6] / 4294967296.0,
                            (double)values[7] / 4294967296.0));
    }
    else if (im->format == LITRYN_TEXT_SVG_DRAWING)
    {
        /* `<svg xmlns="http://www.w3.org/2000/svg"/>`: nothing; the drawing follows. */
        TRY(literal(w, " preserveAspectRatio=\"none\" href=\"data:image/svg+xml;base64,"
                       "PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciLz4="));
    }
    else
    {
        TRY(literal(w, " preserveAspectRatio=\"none\" href=\""));
        TRY(image_href(w, im));
    }
    TRY(literal(w, "\"/></svg>"));
    ++w->work.graphics;
    return LITRYN_OK;
}

/* Fixed spelling of one Q31.32 value. */
static litryn_result fixed_text(writer *w, int64_t value)
{
    litryn_text_svg_decimal text;
    TRY(litryn_text_svg_format_number((double)value / 4294967296.0, &text));
    return litryn_text_svg_append(w, text.bytes, text.length);
}

static litryn_result svg_path_data(writer *w, const litryn_path_segment *path, size_t count,
                                   int64_t dx, int64_t dy)
{
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_segment *s = &path[i];
        static const char *const verbs[] = {"M ", "L ", "Q ", "C ", "Z"};
        static const unsigned points[] = {1, 1, 2, 3, 0};
        TRY(literal(w, i ? " " : ""));
        TRY(literal(w, verbs[s->verb]));
        for (unsigned k = 0; k < points[s->verb]; ++k)
        {
            if (k)
            {
                TRY(literal(w, " "));
            }
            TRY(fixed_text(w, s->x[k] + dx));
            TRY(literal(w, " "));
            TRY(fixed_text(w, s->y[k] + dy));
        }
    }
    return LITRYN_OK;
}

static litryn_result ordinal_id(writer *w, const char *prefix, size_t page, size_t ordinal)
{
    TRY(literal(w, prefix));
    TRY(integer(w, page));
    TRY(literal(w, "_"));
    return integer(w, ordinal);
}

static const char *const css_blends[BLEND_MODES] = {
    "normal",      "multiply",   "screen",     "overlay",    "darken",     "lighten",
    "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion",
    "hue",         "saturation", "color",      "luminosity"};

/* The transparency groups and masks among `graphics`: PDF's forms and graphics states, assigned in
 * stream order so object 3 can name them all, and litryn_text_svg_scope_regions' regions. */
size_t litryn_text_svg_scope_forms(const litryn_text_svg_graphic *graphics, size_t count)
{
    size_t forms = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        forms += g->op == LITRYN_TEXT_SVG_MASK_OPEN ||
                 (g->op == LITRYN_TEXT_SVG_OPEN && scope_group(&g->scope));
    }
    return forms;
}

/* Page `p`'s media box in inches, y down as the page is drawn (x0 y0 x1 y1): the PDF's MediaBox,
 * the standalone SVG's viewport, its paper where the writer has no bleed. */
static void media_inches(const writer *w, const litryn_text_display_view *v, size_t p,
                         double out[4])
{
    const double one = 4294967296.0;
    static const litryn_layout_unit none[4] = {0};
    const litryn_layout_unit *reach = w->bleed ? w->bleed[p].media : none; /* Top, right, ... */
    out[0] = -(double)reach[3] / one;
    out[1] = -(double)reach[0] / one;
    out[2] = ((double)v->page_boxes[p].paper_width + (double)reach[1]) / one;
    out[3] = ((double)v->page_boxes[p].paper_height + (double)reach[2]) / one;
}

/* Rectangle `r` (x0 y0 x1 y1) in the space map `m` (x' = a x + c y + e, y' = b x + d y + f)
 * takes to it: the box of its corners mapped back, within the numbers the writers write; empty
 * when the map is singular, since then nothing it maps shows. */
static void unmapped_box(const double m[6], const double r[4], double out[4])
{
    const double det = m[0] * m[3] - m[1] * m[2];
    out[0] = out[1] = INFINITY;
    out[2] = out[3] = -INFINITY;
    if (!(fabs(det) > 0) || !isfinite(det))
    {
        return;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        const double x = r[k & 1 ? 2 : 0] - m[4], y = r[k & 2 ? 3 : 1] - m[5];
        const double u = (m[3] * x - m[2] * y) / det, v = (m[0] * y - m[1] * x) / det;
        out[0] = u < out[0] ? u : out[0];
        out[1] = v < out[1] ? v : out[1];
        out[2] = u > out[2] ? u : out[2];
        out[3] = v > out[3] ? v : out[3];
    }
    for (size_t k = 0; k < 4; ++k)
    {
        out[k] = out[k] < -1000000 ? -1000000 : out[k] > 1000000 ? 1000000 : out[k];
    }
}

/* The region each transparency group and each mask of graphics [first, end) bounds, in stream
 * order as PDF numbers their forms (regions[4 k] x0 y0 x1 y1 for the k-th): its page's media box
 * and FORM_ROOM around it in the space the group paints in, every enclosing scope's map undone,
 * since nothing beyond the media shows; a mask's, the union of those of the groups it masks,
 * whose space is its own, empty where none does. masks[n] is the region of the page's n-th mask.
 */
litryn_result litryn_text_svg_scope_regions(const writer *w, const litryn_text_display_view *v,
                                            size_t first, size_t end, size_t *masks,
                                            double *regions, size_t region_count)
{
    litryn_vector maps; /* The open scopes' maps to the page, innermost last. */
    TRY(litryn_vector_init(&maps, w->bytes.allocator, 6 * sizeof(double), _Alignof(double)));
    litryn_result status = LITRYN_OK;
    double media[4] = {0};
    size_t next = 0, page = SIZE_MAX, ordinal = 0;
    for (size_t i = first; status == LITRYN_OK && i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &w->graphics[i];
        if (g->page != page)
        {
            page = g->page;
            ordinal = 0;
            media_inches(w, v, page, media);
        }
        const bool group = g->op == LITRYN_TEXT_SVG_OPEN && scope_group(&g->scope);
        if ((g->op == LITRYN_TEXT_SVG_MASK_OPEN || group) && next == region_count)
        {
            status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        else if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            double *region = &regions[next * 4];
            region[0] = region[1] = INFINITY;
            region[2] = region[3] = -INFINITY;
            masks[ordinal++] = next++;
        }
        else if (g->op == LITRYN_TEXT_SVG_CLOSE)
        {
            status = maps.length ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
            maps.length -= maps.length != 0;
        }
        else if (g->op == LITRYN_TEXT_SVG_OPEN)
        {
            static const double identity[6] = {1, 0, 0, 1, 0, 0};
            const double *p =
                maps.length ? (const double *)maps.data + (maps.length - 1) * 6 : identity;
            const litryn_affine *a = &g->scope.matrix;
            const double one = 4294967296.0;
            const double m[6] = {(double)a->a / one, (double)a->b / one, (double)a->c / one,
                                 (double)a->d / one, (double)a->e / one, (double)a->f / one};
            const double map[6] = {
                p[0] * m[0] + p[2] * m[1],        p[1] * m[0] + p[3] * m[1],
                p[0] * m[2] + p[2] * m[3],        p[1] * m[2] + p[3] * m[3],
                p[0] * m[4] + p[2] * m[5] + p[4], p[1] * m[4] + p[3] * m[5] + p[5]};
            status = litryn_vector_append(&maps, map, 1);
            if (status != LITRYN_OK || !group)
            {
                continue;
            }
            const double room[4] = {media[0] - FORM_ROOM, media[1] - FORM_ROOM,
                                    media[2] + FORM_ROOM, media[3] + FORM_ROOM};
            double *region = &regions[next++ * 4];
            unmapped_box(map, room, region);
            if (g->scope.mask > ordinal)
            {
                status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            else if (g->scope.mask)
            {
                double *masked = &regions[masks[g->scope.mask - 1] * 4];
                for (size_t k = 0; k < 2; ++k)
                {
                    masked[k] = region[k] < masked[k] ? region[k] : masked[k];
                    masked[k + 2] = region[k + 2] > masked[k + 2] ? region[k + 2] : masked[k + 2];
                }
            }
        }
    }
    litryn_vector_destroy(&maps);
    TRY(status);
    return next == region_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result svg_open(writer *w, const litryn_text_svg_graphic *g)
{
    const litryn_text_svg_scope *scope = &g->scope;
    size_t clip = 0;
    if (scope->clipped)
    {
        clip = ++w->clip_ordinal;
        TRY(literal(w, "<clipPath id=\""));
        TRY(ordinal_id(w, "litryn-clip-", g->page, clip));
        TRY(literal(w, "\">"));
        if (scope->clip_count)
        {
            TRY(literal(w, "<path d=\""));
            TRY(svg_path_data(w, scope->clip, scope->clip_count, 0, 0));
            TRY(literal(w, scope->clip_even_odd ? "\" clip-rule=\"evenodd\"/>" : "\"/>"));
        }
        TRY(literal(w, "</clipPath>"));
    }
    TRY(literal(w, "<g data-scope=\"1\""));
    if (scope->figure)
    {
        TRY(literal(w, " data-figure=\""));
        TRY(literal(w, scope->figure_story_id));
        TRY(literal(w, " "));
        TRY(integer(w, scope->figure - 1));
        TRY(literal(w, "\""));
    }
    if (scope->object)
    {
        TRY(literal(w, " data-object=\""));
        TRY(literal(w, scope->figure_story_id));
        TRY(literal(w, " "));
        TRY(integer(w, scope->object - 1));
        TRY(literal(w, "\""));
    }
    if (scope->object && scope->free)
    {
        TRY(literal(w, scope->free == LITRYN_TEXT_SVG_FREE_SIZE ? " data-free=\"size\""
                                                                : " data-free=\"move\""));
    }
    if (!litryn_affine_is_identity(&scope->matrix))
    {
        const int64_t m[] = {scope->matrix.a, scope->matrix.b, scope->matrix.c,
                             scope->matrix.d, scope->matrix.e, scope->matrix.f};
        TRY(literal(w, " transform=\"matrix("));
        for (size_t i = 0; i < 6; ++i)
        {
            if (i)
            {
                TRY(literal(w, " "));
            }
            TRY(fixed_text(w, m[i]));
        }
        TRY(literal(w, ")\""));
    }
    if (scope->clipped)
    {
        TRY(literal(w, " clip-path=\"url(#"));
        TRY(ordinal_id(w, "litryn-clip-", g->page, clip));
        TRY(literal(w, ")\""));
    }
    if (scope->mask)
    {
        TRY(literal(w, " mask=\"url(#"));
        TRY(ordinal_id(w, "litryn-mask-", g->page, scope->mask));
        TRY(literal(w, ")\""));
    }
    if (scope->opacity != LITRYN_AFFINE_ONE)
    {
        TRY(literal(w, " opacity=\""));
        TRY(fixed_text(w, scope->opacity));
        TRY(literal(w, "\""));
    }
    if (scope->blend)
    {
        TRY(literal(w, " style=\"mix-blend-mode:"));
        TRY(literal(w, css_blends[scope->blend]));
        TRY(literal(w, "\""));
    }
    return literal(w, ">");
}

/* A stroke's line beyond its width (LANGUAGE §5), as SVG writes it: caps, joins and dashes
 * where not SVG's own defaults, and an aligned stroke's clip. */
static litryn_result svg_stroke_style(writer *w, const litryn_text_svg_graphic *g, size_t clip)
{
    static const char *const caps[] = {"", " stroke-linecap=\"round\"",
                                       " stroke-linecap=\"square\""};
    static const char *const joins[] = {"", " stroke-linejoin=\"round\"",
                                        " stroke-linejoin=\"bevel\""};
    TRY(literal(w, caps[g->cap]));
    TRY(literal(w, joins[g->join]));
    if (g->miter && g->miter != INT64_C(4) << 32)
    {
        litryn_text_svg_decimal limit;
        TRY(litryn_text_svg_format_number((double)g->miter / 4294967296.0, &limit));
        TRY(literal(w, " stroke-miterlimit=\""));
        TRY(litryn_text_svg_append(w, limit.bytes, limit.length));
        TRY(literal(w, "\""));
    }
    if (g->dash_count)
    {
        TRY(literal(w, " stroke-dasharray=\""));
        for (size_t i = 0; i < g->dash_count; ++i)
        {
            litryn_text_svg_decimal length;
            TRY(litryn_text_svg_format_number((double)g->dash[i] / 4294967296.0, &length));
            TRY(literal(w, i ? " " : ""));
            TRY(litryn_text_svg_append(w, length.bytes, length.length));
        }
        TRY(literal(w, "\""));
    }
    if (g->align)
    {
        TRY(literal(w, " clip-path=\"url(#"));
        TRY(ordinal_id(w, "litryn-clip-", g->page, clip));
        TRY(literal(w, ")\""));
    }
    return LITRYN_OK;
}

/* An aligned stroke's clip, defined before the stroke: its outline inside, non-zero, or the
 * room around it with the outline taken out, even-odd, outside. */
static litryn_result svg_stroke_clip(writer *w, const litryn_text_svg_graphic *g,
                                     const litryn_path_segment *path, size_t count, size_t *clip)
{
    *clip = ++w->clip_ordinal;
    TRY(literal(w, "<clipPath id=\""));
    TRY(ordinal_id(w, "litryn-clip-", g->page, *clip));
    TRY(literal(w, "\"><path d=\""));
    if (g->align == 2)
    {
        litryn_path_segment room[5];
        stroke_room(g, room);
        TRY(svg_path_data(w, room, 5, 0, 0));
        TRY(literal(w, " "));
    }
    TRY(svg_path_data(w, path, count, g->left, g->top));
    return literal(w, g->align == 2 ? "\" clip-rule=\"evenodd\"/></clipPath>" : "\"/></clipPath>");
}

/* A mask's region, the rest of its element (litryn_text_svg_scope_regions): rounded outward to
 * thousandths of an inch, or nothing at all for an empty one, whose group shows nothing. */
static litryn_result svg_mask_region(writer *w, const double region[4])
{
    static const char *const names[] = {" x=\"", "\" y=\"", "\" width=\"", "\" height=\""};
    double values[4] = {0};
    if (region[0] <= region[2] && region[1] <= region[3])
    {
        values[0] = floor(region[0] * 1000) / 1000;
        values[1] = floor(region[1] * 1000) / 1000;
        values[2] = ceil(region[2] * 1000) / 1000 - values[0];
        values[3] = ceil(region[3] * 1000) / 1000 - values[1];
    }
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(literal(w, names[k]));
        TRY(number(w, values[k]));
    }
    return literal(w, "\">");
}

void litryn_text_svg_mask_regions_release(writer *w)
{
    litryn_deallocate(w->bytes.allocator, w->mask_regions,
                      w->mask_region_count * 4 * sizeof(double), _Alignof(double));
    litryn_deallocate(w->bytes.allocator, w->mask_slots, w->mask_slot_count * sizeof(size_t),
                      _Alignof(size_t));
    w->mask_regions = NULL;
    w->mask_slots = NULL;
    w->mask_region_count = w->mask_slot_count = 0;
}

/* Page `p`'s masks' regions, its graphics from `first`, for its <mask> elements to bound. */
static litryn_result svg_mask_regions(writer *w, const litryn_text_display_view *v, size_t p,
                                      size_t first)
{
    litryn_text_svg_mask_regions_release(w);
    size_t end = first, masks = 0;
    while (end < w->graphic_count && w->graphics[end].page == p)
    {
        masks += w->graphics[end++].op == LITRYN_TEXT_SVG_MASK_OPEN;
    }
    if (!masks)
    {
        return LITRYN_OK;
    }
    const size_t regions = litryn_text_svg_scope_forms(w->graphics + first, end - first);
    if (regions > SIZE_MAX / (4 * sizeof(double)) || masks > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, regions * 4 * sizeof(double), _Alignof(double),
                        (void **)&w->mask_regions));
    w->mask_region_count = regions;
    TRY(litryn_allocate(w->bytes.allocator, masks * sizeof(size_t), _Alignof(size_t),
                        (void **)&w->mask_slots));
    w->mask_slot_count = masks;
    return litryn_text_svg_scope_regions(w, v, first, end, w->mask_slots, w->mask_regions, regions);
}

static litryn_result graphic(writer *w, const litryn_text_svg_graphic *g)
{
    switch (g->op)
    {
        case LITRYN_TEXT_SVG_OPEN:
            return svg_open(w, g);
        case LITRYN_TEXT_SVG_CLOSE:
            return literal(w, "</g>");
        case LITRYN_TEXT_SVG_MASK_OPEN:
            TRY(literal(w, "<mask id=\""));
            TRY(ordinal_id(w, "litryn-mask-", g->page, ++w->mask_ordinal));
            TRY(literal(w, "\" mask-type=\"alpha\" maskUnits=\"userSpaceOnUse\""));
            if (w->mask_ordinal > w->mask_slot_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            return svg_mask_region(w, &w->mask_regions[w->mask_slots[w->mask_ordinal - 1] * 4]);
        case LITRYN_TEXT_SVG_MASK_CLOSE:
            return literal(w, "</mask>");
        case LITRYN_TEXT_SVG_PAINT:
            break;
    }
    if (g->image.encoded)
    {
        return raster(w, g);
    }
    if (g->gradient.count)
    {
        TRY(svg_gradient(w, g)); /* A fill's, or a stroke's (LANGUAGE §5). */
    }
    const litryn_path_segment *path = g->path ? g->path : g->outline_count ? g->outline : NULL;
    if (path)
    {
        /* A filled outline, kind 2, or a stroked one, kind 3. */
        const size_t count = g->path ? g->path_count : g->outline_count;
        const litryn_layout_unit extent[] = {g->left, g->top, g->right, g->bottom,
                                             g->outlined ? g->stroke : 0};
        size_t clip = 0;
        if (g->outlined && g->align)
        {
            TRY(svg_stroke_clip(w, g, path, count, &clip));
        }
        TRY(literal(w, "<path data-graphic=\"1 "));
        TRY(integer(w, g->source));
        TRY(literal(w, g->outlined ? " 3 " : g->head ? " 4 " : " 2 "));
        for (size_t i = 0; i < 5; ++i)
        {
            TRY(signed_integer(w, extent[i]));
            TRY(literal(w, " "));
        }
        for (size_t i = 0; i < 3; ++i)
        {
            TRY(integer(w, g->rgb[i]));
            if (i != 2)
            {
                TRY(literal(w, " "));
            }
        }
        TRY(literal(w, "\" d=\""));
        TRY(svg_path_data(w, path, count, g->left, g->top));
        if (g->outlined)
        {
            /* An aligned stroke is drawn twice as wide, half of it clipped away. */
            litryn_text_svg_decimal width;
            TRY(litryn_text_svg_format_number(
                (double)(g->align ? 2 * g->stroke : g->stroke) / 4294967296.0, &width));
            TRY(literal(w, "\" fill=\"none\" stroke=\""));
            TRY(shape_fill(w, g));
            TRY(literal(w, "\" stroke-width=\""));
            TRY(litryn_text_svg_append(w, width.bytes, width.length));
            TRY(literal(w, "\""));
            TRY(svg_stroke_style(w, g, clip));
            TRY(svg_ink(w, g->gradient.count ? &(const litryn_ink){0} : &g->ink, g->overprint));
            TRY(literal(w, " pointer-events=\"none\"/>"));
            ++w->work.graphics;
            return LITRYN_OK;
        }
        else
        {
            TRY(literal(w, "\" fill=\""));
            TRY(shape_fill(w, g));
        }
        TRY(literal(w, g->even_odd ? "\" fill-rule=\"evenodd\"" : "\""));
        TRY(svg_ink(w, g->gradient.count ? &(const litryn_ink){0} : &g->ink, g->overprint));
        TRY(literal(w, " pointer-events=\"none\"/>"));
        ++w->work.graphics;
        return LITRYN_OK;
    }
    const litryn_layout_unit values[] = {g->left, g->top, g->right, g->bottom, g->stroke};
    litryn_text_svg_decimal coordinates[5];
    for (size_t i = 0; i < 5; ++i)
    {
        TRY(litryn_text_svg_format_number((double)values[i] / 4294967296.0, &coordinates[i]));
    }
    const bool same_x = !strcmp(coordinates[0].bytes, coordinates[2].bytes);
    const bool same_y = !strcmp(coordinates[1].bytes, coordinates[3].bytes);
    if (g->line ? ((same_x && same_y) || !strcmp(coordinates[4].bytes, "0.000000000"))
                : (same_x || same_y))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(literal(w, "<path data-graphic=\"1 "));
    TRY(integer(w, g->source));
    TRY(literal(w, g->line ? " 1 " : " 0 "));
    for (size_t i = 0; i < 5; ++i)
    {
        TRY(signed_integer(w, values[i]));
        TRY(literal(w, " "));
    }
    for (size_t i = 0; i < 3; ++i)
    {
        TRY(integer(w, g->rgb[i]));
        if (i != 2)
        {
            TRY(literal(w, " "));
        }
    }
    TRY(literal(w, "\" d=\"M "));
    TRY(litryn_text_svg_append(w, coordinates[0].bytes, coordinates[0].length));
    TRY(literal(w, " "));
    TRY(litryn_text_svg_append(w, coordinates[1].bytes, coordinates[1].length));
    TRY(literal(w, " L "));
    TRY(litryn_text_svg_append(w, coordinates[2].bytes, coordinates[2].length));
    TRY(literal(w, " "));
    TRY(litryn_text_svg_append(w, coordinates[g->line ? 3 : 1].bytes,
                               coordinates[g->line ? 3 : 1].length));
    if (!g->line)
    {
        TRY(literal(w, " L "));
        TRY(litryn_text_svg_append(w, coordinates[2].bytes, coordinates[2].length));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_append(w, coordinates[3].bytes, coordinates[3].length));
        TRY(literal(w, " L "));
        TRY(litryn_text_svg_append(w, coordinates[0].bytes, coordinates[0].length));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_append(w, coordinates[3].bytes, coordinates[3].length));
        TRY(literal(w, " Z"));
    }
    TRY(literal(w, g->line ? "\" fill=\"none\" stroke=\"" : "\" fill=\""));
    TRY(shape_fill(w, g));
    if (g->line)
    {
        TRY(literal(w, "\" stroke-width=\""));
        TRY(litryn_text_svg_append(w, coordinates[4].bytes, coordinates[4].length));
        TRY(literal(w, "\""));
        TRY(svg_stroke_style(w, g, 0));
        TRY(svg_ink(w, g->gradient.count ? &(const litryn_ink){0} : &g->ink, g->overprint));
        TRY(literal(w, " pointer-events=\"none\"/>"));
        ++w->work.graphics;
        return LITRYN_OK;
    }
    TRY(literal(w, "\""));
    TRY(svg_ink(w, g->gradient.count ? &(const litryn_ink){0} : &g->ink, g->overprint));
    TRY(literal(w, " pointer-events=\"none\"/>"));
    ++w->work.graphics;
    return LITRYN_OK;
}

static litryn_result scale_metric(litryn_layout_unit size, litryn_u32 upem, hb_position_t value,
                                  bool up, litryn_layout_unit *out)
{
    const litryn_layout_unit magnitude = value < 0 ? -(litryn_layout_unit)value : value;
    if (size <= 0 || !upem || (magnitude && magnitude > INT64_MAX / size))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_layout_unit product = magnitude * size;
    litryn_layout_unit quotient = product / (litryn_layout_unit)upem;
    const bool exact = product % (litryn_layout_unit)upem == 0;
    /* Floor for signed positions, ceiling for thickness: a stroke never vanishes. */
    if (!exact && (value < 0) != up)
    {
        ++quotient;
    }
    *out = value < 0 ? -quotient : quotient;
    return LITRYN_OK;
}

/* OS/2 yStrikeoutPosition is the stroke top above the baseline, yStrikeoutSize
 * its thickness, in design units (fonts are scaled to units per em); post
 * underlinePosition and underlineThickness the underline's likewise. Missing
 * or zero values use HarfBuzz's documented fallback: half the ascender (an
 * underline's top an eighteenth of an em below the baseline), and one
 * eighteenth of an em. Page coordinates point down. */
static litryn_result rule_stroke(const litryn_text_rule *r, hb_font_t *font,
                                 litryn_layout_unit *top, litryn_layout_unit *bottom)
{
    hb_position_t offset = 0;
    hb_position_t size = 0;
    if (r->kind == LITRYN_TEXT_RULE_STRIKE)
    {
        hb_ot_metrics_get_position_with_fallback(font, HB_OT_METRICS_TAG_STRIKEOUT_OFFSET, &offset);
        hb_ot_metrics_get_position_with_fallback(font, HB_OT_METRICS_TAG_STRIKEOUT_SIZE, &size);
    }
    else
    {
        /* post underlinePosition is the stroke's top above the baseline (OpenType `post`;
         * negative below it), as OS/2 yStrikeoutPosition is the strikeout's. An overline has no
         * metric of its own: it stands on the ascender, in the underline's thickness. */
        hb_position_t position = 0;
        hb_ot_metrics_get_position_with_fallback(font, HB_OT_METRICS_TAG_UNDERLINE_SIZE, &size);
        hb_ot_metrics_get_position_with_fallback(font,
                                                 r->kind == LITRYN_TEXT_RULE_UNDERLINE
                                                     ? HB_OT_METRICS_TAG_UNDERLINE_OFFSET
                                                     : HB_OT_METRICS_TAG_HORIZONTAL_ASCENDER,
                                                 &position);
        offset = r->kind == LITRYN_TEXT_RULE_UNDERLINE ? position : position + size;
    }
    if (size <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_layout_unit rise;
    litryn_layout_unit thickness;
    TRY(scale_metric(r->materialized_size, r->units_per_em, offset, false, &rise));
    TRY(scale_metric(r->materialized_size, r->units_per_em, size, true, &thickness));
    if ((rise > 0 && r->baseline < INT64_MIN + rise) ||
        (rise < 0 && r->baseline > INT64_MAX + rise))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *top = r->baseline - rise;
    if (*top > INT64_MAX - thickness)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *bottom = *top + thickness;
    if (r->line_set)
    {
        /* An underline drawn as a line (LANGUAGE §5): its own width about the face's centre,
         * or about its offset below the baseline; the half-unit rounds up. */
        const litryn_layout_unit bound = INT64_C(1) << 61;
        const litryn_layout_unit width = r->line_set & 1u ? r->line_width : thickness;
        const litryn_layout_unit below = r->line_offset;
        if (width <= 0 || width > bound || below < -bound || below > bound ||
            r->baseline < -bound || r->baseline > bound || *top < -bound || *top > bound)
        {
            return LITRYN_ERROR_LIMIT;
        }
        const litryn_layout_unit twice_centre =
            r->line_set & 2u ? 2 * (r->baseline + below) : 2 * *top + thickness;
        const litryn_layout_unit twice_top = twice_centre - width;
        *top = twice_top >= 0 ? twice_top / 2 : -((-twice_top + 1) / 2);
        *bottom = *top + width;
    }
    return LITRYN_OK;
}

/* A share or a Lab coordinate exactly: `v` over `one` (10000 or 100), a whole and at most its
 * decimals, no trailing zero. */
static litryn_result ink_decimal(writer *w, int64_t v, litryn_u64 one)
{
    char text[48];
    const bool negative = v < 0;
    const litryn_u64 m = negative ? (litryn_u64)0 - (litryn_u64)v : (litryn_u64)v;
    int n = snprintf(text, 24, "%s%" PRIu64, negative ? "-" : "", m / one);
    const litryn_u64 fraction = m % one;
    if (n < 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (fraction)
    {
        const int digits = one == LITRYN_INK_ONE ? 4 : 2;
        char decimals[24]; /* Room for any u64, which GCC's Debug build checks. */
        (void)snprintf(decimals, sizeof(decimals), "%0*" PRIu64, digits, fraction);
        int kept = digits;
        while (kept && decimals[kept - 1] == '0')
        {
            --kept;
        }
        text[n++] = '.';
        memcpy(text + n, decimals, (size_t)kept);
        n += kept;
    }
    return litryn_text_svg_append(w, text, w->pdf ? pdf_short(text, (size_t)n) : (size_t)n);
}

/* An ink's components as its PDF space reads them: grey's level (one less its share of black),
 * CMYK, Lab's L, a and b, or a spot's or registration's tint; each followed by a space, or with
 * `separated` only between them. */
static litryn_result ink_values(writer *w, const litryn_ink *ink, bool separated)
{
    int64_t values[4];
    size_t count = 1;
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            values[0] = (int64_t)LITRYN_INK_ONE - ink->value[0];
            break;
        case LITRYN_INK_CMYK:
            for (size_t i = 0; i < 4; ++i)
            {
                values[i] = ink->value[i];
            }
            count = 4;
            break;
        case LITRYN_INK_LAB:
            values[0] = ink->value[0];
            values[1] = (int64_t)ink->value[1] - LITRYN_INK_LAB_OFFSET;
            values[2] = (int64_t)ink->value[2] - LITRYN_INK_LAB_OFFSET;
            count = 3;
            break;
        default:
            values[0] = ink->value[0];
            break;
    }
    for (size_t i = 0; i < count; ++i)
    {
        TRY(literal(w, separated && i ? " " : ""));
        TRY(ink_decimal(w, values[i], ink->space == LITRYN_INK_LAB ? 100 : LITRYN_INK_ONE));
        TRY(literal(w, separated ? "" : " "));
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_ink_components(writer *w, const litryn_ink *ink)
{
    return ink_values(w, ink, false);
}

/* What an ink is, for a reader of the SVG and HTML, which show its preview: ` data-ink="cmyk c m
 * y k"` (with ` black` for the built-in), `gray share`, `lab L a b`, `spot index tint` or
 * `registration tint`, and ` data-overprint="1"`. Neither is written for sRGB, nor in the
 * editor's glyph-run form, whose reader admits none. */
static litryn_result svg_ink(writer *w, const litryn_ink *ink, bool overprint)
{
    if (w->limits.glyph_runs)
    {
        return LITRYN_OK;
    }
    if (ink->space)
    {
        static const char *const spaces[] = {"",     "gray ", "cmyk ",
                                             "lab ", "spot ", "registration "};
        TRY(literal(w, " data-ink=\""));
        TRY(literal(w, ink->space < 6 ? spaces[ink->space] : ""));
        if (ink->space == LITRYN_INK_SPOT)
        {
            TRY(integer(w, ink->spot));
            TRY(literal(w, " "));
        }
        /* Grey as its share, which is what source writes; the rest as the PDF's components. */
        TRY(ink->space == LITRYN_INK_GRAY ? ink_decimal(w, ink->value[0], LITRYN_INK_ONE)
                                          : ink_values(w, ink, true));
        TRY(literal(w, ink->flags & LITRYN_INK_BLACK ? " black\"" : "\""));
    }
    return literal(w, overprint ? " data-overprint=\"1\"" : "");
}

/* The colour operators for an ink, stroking or not: sRGB's rg, grey's g, CMYK's k (or the
 * profile's space), Lab's, a spot's and registration's named spaces with scn. */
litryn_result litryn_text_svg_pdf_color(writer *w, litryn_u32 rgb, const litryn_ink *ink,
                                        bool stroke)
{
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            TRY(litryn_text_svg_ink_components(w, ink));
            return literal(w, stroke ? "G\n" : "g\n");
        case LITRYN_INK_CMYK:
            /* DeviceCMYK always, which a profile characterises as the output intent: nonzero
             * overprint mode applies to it alone. */
            TRY(litryn_text_svg_ink_components(w, ink));
            return literal(w, stroke ? "K\n" : "k\n");
        case LITRYN_INK_LAB:
            TRY(literal(w, stroke ? "/lab CS " : "/lab cs "));
            break;
        case LITRYN_INK_SPOT:
            if (!w->inks || ink->spot >= w->inks->spot_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(literal(w, "/sp"));
            TRY(integer(w, ink->spot));
            TRY(literal(w, stroke ? " CS " : " cs "));
            break;
        case LITRYN_INK_REGISTRATION:
            TRY(literal(w, stroke ? "/all CS " : "/all cs "));
            break;
        default:
        {
            const double channels[] = {(double)((rgb >> 16) & 255u) / 255.0,
                                       (double)((rgb >> 8) & 255u) / 255.0,
                                       (double)(rgb & 255u) / 255.0};
            if (w->pdfx)
            {
                /* PDF/X-4: sRGB characterised by its profile, never DeviceRGB. */
                TRY(literal(w, stroke ? "/srgb CS " : "/srgb cs "));
                TRY(litryn_text_svg_pdf_numbers(w, channels, 3));
                return literal(w, stroke ? "SCN\n" : "scn\n");
            }
            TRY(litryn_text_svg_pdf_numbers(w, channels, 3));
            return literal(w, stroke ? "RG\n" : "rg\n");
        }
    }
    TRY(litryn_text_svg_ink_components(w, ink));
    return literal(w, stroke ? "SCN\n" : "scn\n");
}

/* An authored text color; absent, the root's black shows through. */
static litryn_result svg_fill(writer *w, litryn_u32 color)
{
    if (!color)
    {
        return LITRYN_OK;
    }
    static const char digits[] = "0123456789abcdef";
    char fill[7];
    for (size_t i = 0; i < 6; ++i)
    {
        fill[i] = digits[(color >> (20 - 4 * i)) & 15u];
    }
    TRY(literal(w, " fill=\"#"));
    TRY(litryn_text_svg_append(w, fill, 6));
    return literal(w, "\"");
}

/* Fill color for what follows, inside a q ... Q. Absent, the page's black stands. */
static litryn_result pdf_fill(writer *w, litryn_u32 color, const litryn_ink *ink)
{
    if (!color)
    {
        return LITRYN_OK;
    }
    return litryn_text_svg_pdf_color(w, color, ink, false);
}

/* A text-stroke's outline: glyph d's outline through its transform, written in page coordinates,
 * so the pen that strokes it is a page-space width whatever the glyph's own horizontal scale or
 * turn (the coordinator's decision). */
litryn_result litryn_text_svg_glyph_stroke_path(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                                const litryn_text_draw *d,
                                                const double transform[6])
{
    const size_t before = w->work.segments;
    w->outline_matrix = transform;
    litryn_result drawn = LITRYN_OK;
    const bool ok =
        draw_face_glyph(fonts, d->geometry.face.value, d->geometry.glyph, draw, w, &drawn);
    w->outline_matrix = NULL;
    TRY(drawn);
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    if (w->draw_budget < 0)
    {
        return LITRYN_ERROR_LIMIT;
    }
    return ok && w->work.segments != before ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The shade gradient `index` (the view's, plus one) paints text or a text line on line `line` with
 * (LANGUAGE §5): its gradient spanning the box of the frame the line stands in
 * (litryn_text_svg_line.box), the text's object, as a filled shape's spans its own; found or added
 * in w->text_shades, *out its index. */
litryn_result litryn_text_svg_text_shade_find(writer *w, const litryn_text_display_view *v,
                                              litryn_u32 index, size_t line, size_t *out)
{
    if (!index || index > v->gradient_count || !w->order)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_gradient *gradient = &v->gradients[index - 1];
    const litryn_layout_unit *box = w->order[line].box;
    for (size_t k = w->text_shade_count; k-- > 0;)
    {
        const text_shade *t = &w->text_shades[k];
        if (!memcmp(t->box, box, sizeof(t->box)) &&
            (t->gradient == index ||
             litryn_gradient_equal(&v->gradients[t->gradient - 1], gradient)))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    const litryn_gradient_stop *stops = NULL;
    size_t count = 0;
    if (box[0] >= box[2] || box[1] >= box[3] ||
        !litryn_stop_table_gradient(v->stops, gradient->stops, &stops, &count) ||
        count != gradient->count || count < 2)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (w->text_shade_count == w->text_shade_capacity)
    {
        const size_t grown = w->text_shade_capacity ? 2 * w->text_shade_capacity : 4;
        const size_t room =
            w->limits.storage_bytes > w->temporary_bytes
                ? (w->limits.storage_bytes - w->temporary_bytes) / sizeof(text_shade)
                : 0;
        if (grown - w->text_shade_capacity > room)
        {
            return LITRYN_ERROR_LIMIT;
        }
        text_shade *more = NULL;
        TRY(litryn_allocate(w->bytes.allocator, grown * sizeof(text_shade), _Alignof(text_shade),
                            (void **)&more));
        if (w->text_shade_count)
        {
            memcpy(more, w->text_shades, w->text_shade_count * sizeof(text_shade));
        }
        litryn_deallocate(w->bytes.allocator, w->text_shades,
                          w->text_shade_capacity * sizeof(text_shade), _Alignof(text_shade));
        w->temporary_bytes += (grown - w->text_shade_capacity) * sizeof(text_shade);
        w->text_shades = more;
        w->text_shade_capacity = grown;
    }
    text_shade *t = &w->text_shades[w->text_shade_count];
    *t = (text_shade){.g = {.op = LITRYN_TEXT_SVG_PAINT,
                            .left = box[0],
                            .top = box[1],
                            .right = box[2],
                            .bottom = box[3]},
                      .gradient = index,
                      .page = SIZE_MAX,
                      .run = SIZE_MAX};
    memcpy(t->box, box, sizeof(t->box));
    litryn_text_svg_gradient *gr = &t->g.gradient;
    /* Its stops, the view's, which outlive the writer. */
    gr->count = count;
    gr->stops = stops;
    gr->radial = gradient->radial;
    gr->angle_negative = gradient->angle.negative;
    gr->angle_numerator = gradient->angle.numerator;
    gr->angle_denominator = gradient->angle.denominator;
    for (size_t k = 0; k < count; ++k)
    {
        if (!stops[k].at.denominator || stops[k].at.numerator > stops[k].at.denominator)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *out = w->text_shade_count++;
    return LITRYN_OK;
}

/* A text-stroke in SVG: its outline in page coordinates, unfilled, stroked by its pen, after the
 * glyph it strokes. */
static litryn_result svg_text_stroke(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                     const litryn_text_draw *d, const litryn_text_draw_style *st,
                                     const double transform[6], bool overprint)
{
    static const char *const joins[] = {"", " stroke-linejoin=\"round\"",
                                        " stroke-linejoin=\"bevel\""};
    static const char digits[] = "0123456789abcdef";
    char color[7];
    for (size_t i = 0; i < 6; ++i)
    {
        color[i] = digits[(st->stroke_color >> (20 - 4 * i)) & 15u];
    }
    TRY(literal(w, "<path data-text-stroke=\"\" d=\""));
    TRY(litryn_text_svg_glyph_stroke_path(w, fonts, draw, d, transform));
    TRY(literal(w, "\" fill=\"none\" stroke=\"#"));
    TRY(litryn_text_svg_append(w, color, 6));
    TRY(literal(w, "\" stroke-width=\""));
    TRY(number(w, (double)st->stroke_width / 4294967296.0));
    TRY(literal(w, "\""));
    TRY(literal(w, st->stroke_join < 3 ? joins[st->stroke_join] : ""));
    TRY(svg_ink(w, &st->stroke_ink, overprint));
    return literal(w, " pointer-events=\"none\"/>");
}

/* Gradient text in SVG (LANGUAGE §5): its shade's gradient, defined the first time page p
 * names it, then the glyph's outline in page coordinates filled with it. */
static litryn_result svg_text_gradient(writer *w, const litryn_text_display_view *v,
                                       hb_font_t **fonts, hb_draw_funcs_t *draw,
                                       const litryn_text_draw *d, const litryn_text_draw_style *st,
                                       const double transform[6], size_t p)
{
    size_t k = 0;
    TRY(litryn_text_svg_text_shade_find(w, v, st->gradient, d->geometry.line, &k));
    text_shade *t = &w->text_shades[k];
    if (t->page != p)
    {
        t->g.page = p;
        TRY(svg_gradient(w, &t->g));
        t->page = p;
        t->ordinal = w->gradient_ordinal;
    }
    TRY(literal(w, "<path data-text-gradient=\"\" d=\""));
    TRY(litryn_text_svg_glyph_stroke_path(w, fonts, draw, d, transform));
    TRY(literal(w, "\" fill=\"url(#"));
    TRY(ordinal_id(w, "litryn-gradient-", p, t->ordinal));
    TRY(literal(w, ")\""));
    TRY(svg_ink(w, &(const litryn_ink){0}, st->ink.flags & LITRYN_INK_OVERPRINT));
    return literal(w, " pointer-events=\"none\"/>");
}

/* A rule's corners on the page, (x, y) pairs: its stroke from inline_start to inline_end, its top
 * left, top right, bottom right and bottom left in line space, each turned (litryn_turn_point) as
 * its line's glyphs stand in a turned table cell, or its cluster's on a path
 * (litryn_text_rule.axes). */
static litryn_result rule_corners(const litryn_text_rule *r, hb_font_t *font,
                                  litryn_layout_unit corner[8])
{
    litryn_layout_unit top;
    litryn_layout_unit bottom;
    TRY(rule_stroke(r, font, &top, &bottom));
    const litryn_layout_unit x[4] = {r->inline_start, r->inline_end, r->inline_end,
                                     r->inline_start},
                             y[4] = {top, top, bottom, bottom};
    for (size_t i = 0; i < 4; ++i)
    {
        if (!r->axes[0] && !r->axes[1])
        {
            corner[2 * i] = x[i];
            corner[2 * i + 1] = y[i];
        }
        else
        {
            TRY(litryn_turn_point(r->axes, r->place, r->anchor, x[i], y[i], corner + 2 * i));
        }
    }
    return LITRYN_OK;
}

/* A polynomial's value at `x`, a[0] + a[1] x + ... (degree at most 3). */
static double band_poly(const double *a, size_t degree, double x)
{
    double v = a[degree];
    for (size_t i = degree; i > 0; --i)
    {
        v = v * x + a[i - 1];
    }
    return v;
}

/* The roots in (0, 1) of a polynomial of degree at most 3, in order, into `out` (room for 3):
 * on each piece between the roots of its derivative it is monotone, and a sign change there is
 * bisected to the last bit. */
static size_t band_poly_roots(const double *a, size_t degree, double *out)
{
    if (!degree)
    {
        return 0;
    }
    if (degree == 1)
    {
        const double x = a[1] != 0 ? -a[0] / a[1] : -1;
        out[0] = x;
        return x > 0 && x < 1;
    }
    double d[3], ends[5] = {0};
    for (size_t i = 1; i <= degree; ++i)
    {
        d[i - 1] = (double)i * a[i];
    }
    const size_t turns = band_poly_roots(d, degree - 1, ends + 1);
    ends[turns + 1] = 1;
    size_t n = 0;
    for (size_t k = 0; k <= turns; ++k)
    {
        double lo = ends[k], hi = ends[k + 1];
        const double flo = band_poly(a, degree, lo), fhi = band_poly(a, degree, hi);
        if ((flo < 0) == (fhi < 0) && flo != 0 && fhi != 0)
        {
            continue;
        }
        const bool rising = flo < fhi;
        for (int step = 0; step < 64 && lo < hi; ++step)
        {
            const double mid = lo + (hi - lo) / 2;
            if (mid <= lo || mid >= hi)
            {
                break;
            }
            *((band_poly(a, degree, mid) < 0) == rising ? &lo : &hi) = mid;
        }
        if (lo > 0 && lo < 1)
        {
            out[n++] = lo;
        }
    }
    return n;
}

void litryn_text_svg_band_reach(const double (*p)[2], size_t degree, double low, double high,
                                double *least, double *most)
{
    /* The power basis of u and v (coefficient i of t^i). */
    static const double basis[4][4][4] = {
        {{1}},
        {{1, 0}, {-1, 1}},
        {{1, 0, 0}, {-2, 2, 0}, {1, -2, 1}},
        {{1, 0, 0, 0}, {-3, 3, 0, 0}, {3, -6, 3, 0}, {-1, 3, -3, 1}}};
    double c[2][4] = {{0}};
    for (size_t axis = 0; axis < 2; ++axis)
    {
        for (size_t i = 0; i <= degree; ++i)
        {
            for (size_t j = 0; j <= degree; ++j)
            {
                c[axis][i] += basis[degree][i][j] * p[j][axis];
            }
        }
    }
    double at[3 + 3 + 3 + 2];
    size_t n = 0;
    at[n++] = 0;
    at[n++] = 1;
    for (size_t bound = 0; bound < 2; ++bound)
    {
        double v[4];
        memcpy(v, c[1], sizeof(v));
        v[0] -= bound ? high : low;
        n += band_poly_roots(v, degree, at + n);
    }
    double du[3];
    for (size_t i = 1; i <= degree; ++i)
    {
        du[i - 1] = (double)i * c[0][i];
    }
    n += band_poly_roots(du, degree - 1, at + n);
    /* A root bisected to the last bit may stand a rounding outside the band it bounds. */
    const double slack = (high - low) * 1e-9;
    for (size_t k = 0; k < n; ++k)
    {
        const double v = band_poly(c[1], degree, at[k]);
        if (v >= low - slack && v <= high + slack)
        {
            const double u = band_poly(c[0], degree, at[k]);
            *least = u < *least ? u : *least;
            *most = u > *most ? u : *most;
        }
    }
}

/* Where a glyph's outline meets a rule's band (rule_keep): the glyph's map from its design
 * units to line space in layout units over 2^32 (page space, or a turned cell's line before
 * its turn), the band across [low, high], and the least and greatest u met so far. */
typedef struct band_sink
{
    double m[6];
    double low, high, least, most;
} band_sink;

static void band_point(const band_sink *b, double x, double y, double out[2])
{
    out[0] = b->m[0] * x + b->m[2] * y + b->m[4];
    out[1] = b->m[1] * x + b->m[3] * y + b->m[5];
}

static void band_segment(band_sink *b, const double (*p)[2], size_t degree)
{
    double q[4][2];
    for (size_t i = 0; i <= degree; ++i)
    {
        band_point(b, p[i][0], p[i][1], q[i]);
    }
    litryn_text_svg_band_reach((const double (*)[2])q, degree, b->low, b->high, &b->least,
                               &b->most);
}

static void band_line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)u;
    const double p[2][2] = {{s->current_x, s->current_y}, {x, y}};
    band_segment(d, p, 1);
}

static void band_quad(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b, float x,
                      float y, void *u)
{
    (void)f;
    (void)u;
    const double p[3][2] = {{s->current_x, s->current_y}, {a, b}, {x, y}};
    band_segment(d, p, 2);
}

static void band_cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float a, float b, float c,
                       float e, float x, float y, void *u)
{
    (void)f;
    (void)u;
    const double p[4][2] = {{s->current_x, s->current_y}, {a, b}, {c, e}, {x, y}};
    band_segment(d, p, 3);
}

/* Whether a rule skips ink (LANGUAGE §5): an underline or overline not written `skip: false`
 * nor over a CJK run (LITRYN_TEXT_RULE_WHOLE), on a line that is not bent onto a path. */
static bool rule_skips(const litryn_text_rule *r)
{
    return r->kind != LITRYN_TEXT_RULE_STRIKE && !(r->line_set & LITRYN_TEXT_RULE_WHOLE) &&
           !r->bent;
}

/* The parts of rule i an underline or overline keeps where it skips ink (rule_skips), as an SVG
 * decoration's are cut (app/native_scene.c svg_band_keep): across each glyph of its line from the
 * least to the greatest u where the glyph's own outline meets the rule's band, widened by the
 * band's thickness on either side. Into `spans` (pairs of layout units, ascending and apart, within
 * the rule) the parts kept; *cut false, and `spans` empty, where no glyph meets the band. The
 * band is the rule's in line space, a turned cell's glyphs mapped back through its turn, so every
 * writer and the effect raster cut it alike. */
static litryn_result rule_keep(const litryn_text_display_view *v, size_t i, hb_font_t *const *fonts,
                               litryn_vector *spans, bool *cut)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i), *r = &rule;
    *cut = false;
    spans->length = 0;
    if (!rule_skips(r))
    {
        return LITRYN_OK;
    }
    litryn_layout_unit top, bottom;
    {
        hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1], *font = NULL;
        TRY(litryn_font_opentype_instance(base, r->face.value, &font));
        const litryn_result made = rule_stroke(r, font, &top, &bottom);
        litryn_font_opentype_release(base, font);
        TRY(made);
    }
    const double one = 4294967296.0, th = (double)(bottom - top) / one;
    /* Its line's glyphs among its page's draws (a publication's view keeps no lines). */
    const litryn_text_display_page_records *page = litryn_text_display_records_at(v, r->page);
    /* A turned cell's page point back into its line: anchor + axes^-1 (point - place). */
    const bool turned = r->axes[0] || r->axes[1];
    double inverse[6] = {1, 0, 0, 1, 0, 0};
    if (turned)
    {
        const double a = (double)r->axes[0] / one, b = (double)r->axes[1] / one,
                     c = (double)r->axes[2] / one, d = (double)r->axes[3] / one;
        const double det = a * d - c * b;
        if (!(det != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const double px = (double)r->place[0] / one, py = (double)r->place[1] / one;
        inverse[0] = d / det;
        inverse[1] = -b / det;
        inverse[2] = -c / det;
        inverse[3] = a / det;
        inverse[4] = (double)r->anchor[0] / one - (inverse[0] * px + inverse[2] * py);
        inverse[5] = (double)r->anchor[1] / one - (inverse[1] * px + inverse[3] * py);
    }
    hb_draw_funcs_t *funcs = hb_draw_funcs_create();
    if (!funcs || hb_draw_funcs_is_immutable(funcs))
    {
        hb_draw_funcs_destroy(funcs);
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    hb_draw_funcs_set_line_to_func(funcs, band_line, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(funcs, band_quad, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(funcs, band_cubic, NULL, NULL);
    hb_draw_funcs_make_immutable(funcs);
    const double from = (double)r->inline_start / one, to = (double)r->inline_end / one;
    litryn_result status = LITRYN_OK;
    /* The gaps, in line order of their glyphs; merged below. */
    for (size_t k = 0; status == LITRYN_OK && k < page->draw_count; ++k)
    {
        const litryn_text_draw d = draw_on(v, r->page, page->first_draw + k);
        if (d.geometry.line != r->line)
        {
            continue;
        }
        const litryn_text_draw_style st = style_on(v, r->page, d.style);
        double g[6];
        status = litryn_text_svg_transform(&d, &st, g);
        if (status != LITRYN_OK)
        {
            break;
        }
        band_sink sink = {.low = (double)top / one,
                          .high = (double)bottom / one,
                          .least = INFINITY,
                          .most = -INFINITY};
        /* The glyph's map, then (turned) back into its line. */
        for (size_t c = 0; c < 3; ++c)
        {
            const double x = g[2 * c], y = g[2 * c + 1];
            sink.m[2 * c] = inverse[0] * x + inverse[2] * y + (c == 2 ? inverse[4] : 0);
            sink.m[2 * c + 1] = inverse[1] * x + inverse[3] * y + (c == 2 ? inverse[5] : 0);
        }
        litryn_result drawn = LITRYN_OK;
        (void)draw_face_glyph(fonts, d.geometry.face.value, d.geometry.glyph, funcs, &sink, &drawn);
        status = drawn;
        if (status != LITRYN_OK || !(sink.least <= sink.most))
        {
            continue; /* No ink in the band. */
        }
        const double low = sink.least - th, high = sink.most + th;
        if (high <= from || low >= to)
        {
            continue;
        }
        const litryn_layout_unit gap[2] = {
            low <= from ? r->inline_start : (litryn_layout_unit)floor(low * one),
            high >= to ? r->inline_end : (litryn_layout_unit)ceil(high * one)};
        status = litryn_vector_append(spans, gap, 2);
        *cut = true;
    }
    hb_draw_funcs_destroy(funcs);
    TRY(status);
    if (!*cut)
    {
        spans->length = 0;
        return LITRYN_OK;
    }
    /* Sort the gaps by start (few per rule) and keep what lies between them. */
    litryn_layout_unit *gaps = spans->data;
    const size_t n = spans->length / 2;
    for (size_t a = 1; a < n; ++a)
    {
        const litryn_layout_unit x0 = gaps[2 * a], x1 = gaps[2 * a + 1];
        size_t b = a;
        for (; b && gaps[2 * (b - 1)] > x0; --b)
        {
            gaps[2 * b] = gaps[2 * (b - 1)];
            gaps[2 * b + 1] = gaps[2 * (b - 1) + 1];
        }
        gaps[2 * b] = x0;
        gaps[2 * b + 1] = x1;
    }
    /* The kept parts after the gaps, then moved down over them. */
    litryn_layout_unit at = r->inline_start;
    for (size_t a = 0; a < n; ++a)
    {
        const litryn_layout_unit *gap = (const litryn_layout_unit *)spans->data + 2 * a;
        if (gap[0] > at)
        {
            const litryn_layout_unit piece[2] = {at, gap[0]};
            TRY(litryn_vector_append(spans, piece, 2));
        }
        gap = (const litryn_layout_unit *)spans->data + 2 * a;
        at = gap[1] > at ? gap[1] : at;
    }
    if (at < r->inline_end)
    {
        const litryn_layout_unit piece[2] = {at, r->inline_end};
        TRY(litryn_vector_append(spans, piece, 2));
    }
    const size_t kept = spans->length - 2 * n;
    litryn_layout_unit *all = spans->data;
    memmove(all, all + 2 * n, kept * sizeof(*all));
    spans->length = kept;
    return LITRYN_OK;
}

/* Whether rule i of a view continues the outline of rule i - 1 (litryn_text_rule_joins). */
static bool rule_continues(const litryn_text_display_view *v, size_t i)
{
    if (!i || i >= v->rule_count)
    {
        return false;
    }
    const litryn_text_rule a = litryn_text_display_rule_at(v, i - 1),
                           b = litryn_text_display_rule_at(v, i);
    return litryn_text_rule_joins(&a, &b);
}

/* The outline the writers fill for rule i of a view, (x, y) pairs into `points` (int64_t): its four
 * corners (rule_corners), or for the first piece of a bent rule (litryn_text_rule.bent) the outline
 * of it and every piece that continues it: the top edge left to right and the bottom edge back,
 * each shared edge's two images giving way to their mean, so the pieces join without a gap or an
 * overlap on a curve. `box` its bounds, left, top, right and bottom; *square whether it is that box
 * exactly (upright, or turned by whole quarter turns), which the writers fill as a box. A piece
 * that continues another gives no points: its outline is the first piece's. */
static litryn_result rule_outline(const litryn_text_display_view *v, size_t i, hb_font_t *font,
                                  litryn_vector *points, litryn_layout_unit box[4], bool *square)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i), *r = &rule;
    const int64_t one = INT64_C(1) << 32, a = r->axes[0], b = r->axes[1];
    *square =
        !r->bent && ((!a && !b) || (r->axes[2] == -b && r->axes[3] == a && (a == 0) != (b == 0) &&
                                    (a == one || a == -one || b == one || b == -one)));
    points->length = 0;
    if (rule_continues(v, i))
    {
        return LITRYN_OK;
    }
    size_t end = i + 1;
    while (rule_continues(v, end))
    {
        ++end;
    }
    /* Top edge left to right, then the bottom edge back. */
    litryn_layout_unit corner[8], next[8];
    TRY(rule_corners(r, font, corner));
    TRY(litryn_vector_append(points, corner, 2));
    for (size_t k = i; k < end; ++k)
    {
        if (k + 1 < end)
        {
            const litryn_text_rule after = litryn_text_display_rule_at(v, k + 1);
            TRY(rule_corners(&after, font, next));
            int64_t mean[2];
            litryn_turn_mean(corner + 2, next, mean);
            TRY(litryn_vector_append(points, mean, 2));
            memcpy(corner, next, sizeof(corner));
        }
        else
        {
            TRY(litryn_vector_append(points, corner + 2, 4));
        }
    }
    for (size_t k = end; k-- > i;)
    {
        if (k > i)
        {
            litryn_layout_unit before[8];
            const litryn_text_rule earlier = litryn_text_display_rule_at(v, k - 1);
            TRY(rule_corners(&earlier, font, before));
            int64_t mean[2];
            litryn_turn_mean(corner + 6, before + 4, mean);
            TRY(litryn_vector_append(points, mean, 2));
            memcpy(corner, before, sizeof(corner));
        }
        else
        {
            TRY(litryn_vector_append(points, corner + 6, 2));
        }
    }
    const int64_t *p = points->data;
    box[0] = box[2] = p[0];
    box[1] = box[3] = p[1];
    for (size_t k = 1; k < points->length / 2; ++k)
    {
        box[0] = p[2 * k] < box[0] ? p[2 * k] : box[0];
        box[2] = p[2 * k] > box[2] ? p[2 * k] : box[2];
        box[1] = p[2 * k + 1] < box[1] ? p[2 * k + 1] : box[1];
        box[3] = p[2 * k + 1] > box[3] ? p[2 * k + 1] : box[3];
    }
    return LITRYN_OK;
}

/* rule_outline in the font of the rule's face value, a variable face's instance (its own
 * metrics). */
static litryn_result face_rule_outline(const litryn_text_display_view *v, size_t i,
                                       hb_font_t *const *fonts, litryn_vector *points,
                                       litryn_layout_unit box[4], bool *square)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i), *r = &rule;
    hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1], *font = NULL;
    TRY(litryn_font_opentype_instance(base, r->face.value, &font));
    const litryn_result s = rule_outline(v, i, font, points, box, square);
    litryn_font_opentype_release(base, font);
    return s;
}

/* The box of part [from, to) of a rule that is not bent (rule_keep): its corners' bounds. */
static litryn_result piece_box(const litryn_text_rule *r, litryn_layout_unit from,
                               litryn_layout_unit to, hb_font_t *const *fonts,
                               litryn_layout_unit box[4])
{
    litryn_text_rule piece = *r;
    piece.inline_start = from;
    piece.inline_end = to;
    hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1], *font = NULL;
    TRY(litryn_font_opentype_instance(base, r->face.value, &font));
    litryn_layout_unit corner[8];
    const litryn_result s = rule_corners(&piece, font, corner);
    litryn_font_opentype_release(base, font);
    TRY(s);
    box[0] = box[2] = corner[0];
    box[1] = box[3] = corner[1];
    for (size_t k = 1; k < 4; ++k)
    {
        box[0] = corner[2 * k] < box[0] ? corner[2 * k] : box[0];
        box[2] = corner[2 * k] > box[2] ? corner[2 * k] : box[2];
        box[1] = corner[2 * k + 1] < box[1] ? corner[2 * k + 1] : box[1];
        box[3] = corner[2 * k + 1] > box[3] ? corner[2 * k + 1] : box[3];
    }
    return LITRYN_OK;
}

/* A rule's element up to its outline's end: its tuple (its line, face and bounds) and its box's
 * corners, or a bent rule's outline (`points`, (x, y) pairs) in page inches. */
static litryn_result svg_rule_path(writer *w, const litryn_text_rule *r,
                                   const litryn_layout_unit values[4],
                                   const litryn_text_svg_decimal c[4], const litryn_vector *points)
{
    TRY(literal(w, "<path data-rule=\"1 "));
    TRY(integer(w, r->line));
    TRY(literal(w, " "));
    TRY(integer(w, r->face.value));
    for (size_t i = 0; i < 4; ++i)
    {
        TRY(literal(w, " "));
        TRY(signed_integer(w, values[i]));
    }
    TRY(literal(w, "\" d=\"M "));
    if (points)
    {
        const int64_t *p = points->data;
        for (size_t i = 0; i < points->length / 2; ++i)
        {
            litryn_text_svg_decimal x, y;
            TRY(litryn_text_svg_format_number((double)p[2 * i] / 4294967296.0, &x));
            TRY(litryn_text_svg_format_number((double)p[2 * i + 1] / 4294967296.0, &y));
            if (i)
            {
                TRY(literal(w, " L "));
            }
            TRY(litryn_text_svg_append(w, x.bytes, x.length));
            TRY(literal(w, " "));
            TRY(litryn_text_svg_append(w, y.bytes, y.length));
        }
        return LITRYN_OK;
    }
    const size_t corners[][2] = {{0, 1}, {2, 1}, {2, 3}, {0, 3}};
    for (size_t i = 0; i < 4; ++i)
    {
        if (i)
        {
            TRY(literal(w, " L "));
        }
        TRY(litryn_text_svg_append(w, c[corners[i][0]].bytes, c[corners[i][0]].length));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_append(w, c[corners[i][1]].bytes, c[corners[i][1]].length));
    }
    return LITRYN_OK;
}

/* A rule in SVG; in a gradient (LANGUAGE §5), its line's shade, defined the first time page p
 * names it, as gradient text's is. */
static litryn_result svg_rule(writer *w, const litryn_text_display_view *v, size_t index,
                              hb_font_t **fonts, size_t p)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, index), *r = &rule;
    if (rule_continues(v, index))
    {
        return LITRYN_OK; /* Its outline is its first piece's. */
    }
    text_shade *t = NULL;
    if (r->gradient)
    {
        size_t k = 0;
        TRY(litryn_text_svg_text_shade_find(w, v, r->gradient, r->line, &k));
        t = &w->text_shades[k];
        if (t->page != p)
        {
            t->g.page = p;
            TRY(svg_gradient(w, &t->g));
            t->page = p;
            t->ordinal = w->gradient_ordinal;
        }
    }
    litryn_layout_unit values[4];
    bool square = true, cut = false;
    litryn_vector points, kept;
    TRY(litryn_vector_init(&points, w->bytes.allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_result made = litryn_vector_init(&kept, w->bytes.allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit));
    made = made == LITRYN_OK ? rule_keep(v, index, fonts, &kept, &cut) : made;
    /* One element for the rule, or for each part it keeps where it skips ink: an element of the
     * preview's rule grammar each, a box. */
    const size_t pieces = cut ? kept.length / 2 : 1;
    for (size_t j = 0; made == LITRYN_OK && j < pieces; ++j)
    {
        const litryn_layout_unit *at = (const litryn_layout_unit *)kept.data + 2 * j;
        made = cut ? piece_box(r, at[0], at[1], fonts, values)
                   : face_rule_outline(v, index, fonts, &points, values, &square);
        litryn_text_svg_decimal c[4];
        for (size_t i = 0; made == LITRYN_OK && i < 4; ++i)
        {
            made = litryn_text_svg_format_number((double)values[i] / 4294967296.0, &c[i]);
        }
        made = made == LITRYN_OK ? svg_rule_path(w, r, values, c, square ? NULL : &points) : made;
        made = made == LITRYN_OK ? literal(w, " Z\" pointer-events=\"none\"") : made;
        if (made == LITRYN_OK && t)
        {
            made = literal(w, " fill=\"url(#");
            made = made == LITRYN_OK ? ordinal_id(w, "litryn-gradient-", p, t->ordinal) : made;
            made = made == LITRYN_OK ? literal(w, ")\"") : made;
            made = made == LITRYN_OK ? svg_ink(w, &(const litryn_ink){0}, false) : made;
        }
        else if (made == LITRYN_OK)
        {
            made = svg_fill(w, r->color);
            made = made == LITRYN_OK ? svg_ink(w, &r->ink, false) : made;
        }
        made = made == LITRYN_OK ? literal(w, "/>") : made;
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&points);
    TRY(made);
    ++w->work.rules;
    return LITRYN_OK;
}

static litryn_result pdf_rule_path(writer *w, const litryn_text_display_view *v,
                                   const litryn_text_rule *r, const litryn_layout_unit at[4],
                                   const litryn_vector *points);

/* A rule in PDF: its box filled, or in a gradient (LANGUAGE §5) clipping its line's shade,
 * which `sh` paints as gradient text's does. */
static litryn_result pdf_rule(writer *w, const litryn_text_display_view *v, size_t index,
                              hb_font_t **fonts)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, index), *r = &rule;
    if (rule_continues(v, index))
    {
        return LITRYN_OK; /* Its outline is its first piece's. */
    }
    litryn_layout_unit at[4];
    bool square = true, cut = false;
    litryn_vector points, kept;
    TRY(litryn_vector_init(&points, w->bytes.allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_result made = litryn_vector_init(&kept, w->bytes.allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit));
    made = made == LITRYN_OK ? rule_keep(v, index, fonts, &kept, &cut) : made;
    /* The rule, or each part it keeps where it skips ink (as svg_rule). */
    const size_t pieces = cut ? kept.length / 2 : 1;
    for (size_t j = 0; made == LITRYN_OK && j < pieces; ++j)
    {
        const litryn_layout_unit *part = (const litryn_layout_unit *)kept.data + 2 * j;
        made = cut ? piece_box(r, part[0], part[1], fonts, at)
                   : face_rule_outline(v, index, fonts, &points, at, &square);
        made = made == LITRYN_OK ? pdf_rule_path(w, v, r, at, square ? NULL : &points) : made;
    }
    litryn_vector_destroy(&kept);
    litryn_vector_destroy(&points);
    TRY(made);
    ++w->work.rules;
    return LITRYN_OK;
}

/* pdf_rule's marks: its paint, its box or a bent rule's outline (`points`), and the fill. */
static litryn_result pdf_rule_path(writer *w, const litryn_text_display_view *v,
                                   const litryn_text_rule *r, const litryn_layout_unit at[4],
                                   const litryn_vector *points)
{
    const double box[] = {(double)at[0] / 4294967296.0, (double)at[1] / 4294967296.0,
                          (double)(at[2] - at[0]) / 4294967296.0,
                          (double)(at[3] - at[1]) / 4294967296.0};
    size_t k = 0;
    if (r->gradient)
    {
        TRY(litryn_text_svg_text_shade_find(w, v, r->gradient, r->line, &k));
        TRY(literal(w, "q "));
    }
    else
    {
        TRY(literal(w, "q\n"));
        TRY(pdf_fill(w, r->color, &r->ink));
    }
    if (!points)
    {
        TRY(litryn_text_svg_pdf_numbers(w, box, 4));
        TRY(literal(w, "re"));
    }
    else
    {
        /* A bent rule: its outline's points. */
        const int64_t *p = points->data;
        for (size_t i = 0; i < points->length / 2; ++i)
        {
            const double point[] = {(double)p[2 * i] / 4294967296.0,
                                    (double)p[2 * i + 1] / 4294967296.0};
            TRY(litryn_text_svg_pdf_numbers(w, point, 2));
            TRY(literal(w, i ? "l " : "m "));
        }
        TRY(literal(w, "h"));
    }
    if (r->gradient)
    {
        TRY(literal(w, " W n /tg"));
        TRY(integer(w, k));
        TRY(literal(w, " sh Q\n"));
    }
    else
    {
        TRY(literal(w, " f\nQ\n"));
    }
    return LITRYN_OK;
}

/* Strike spans follow the last glyph of their line, so a line's text and its
 * strokes share one position relative to interleaved graphics. */
litryn_result litryn_text_svg_rules_through(writer *w, const litryn_text_display_view *v,
                                            hb_font_t **fonts, size_t page, size_t line,
                                            size_t *next)
{
    while (*next < v->rule_count && litryn_text_display_rule_at(v, *next).page == page &&
           litryn_text_display_rule_at(v, *next).line <= line)
    {
        TRY(w->pdf ? pdf_rule(w, v, *next, fonts) : svg_rule(w, v, *next, fonts, page));
        ++*next;
    }
    return LITRYN_OK;
}

/* One `paint:glyphs:rules` run per frame painting on this page, in paint order. Lines are
 * ordered by their frame's paint, so a run is contiguous and these counts assign each painted
 * glyph and rule element (rule_elements) to its frame exactly, with no geometry. Only the editor's
 * page section has it: it is workspace data and no proof or page key depends on it. */
/* The elements svg_rule writes for rule i: none for a bent rule's continuing piece, one for each
 * part it keeps where it skips ink, one otherwise. */
static litryn_result rule_elements(writer *w, const litryn_text_display_view *v, size_t i,
                                   hb_font_t **fonts, size_t *count)
{
    *count = 0;
    if (rule_continues(v, i))
    {
        return LITRYN_OK;
    }
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i);
    if (!rule_skips(&rule))
    {
        *count = 1;
        return LITRYN_OK;
    }
    litryn_vector kept;
    bool cut = false;
    TRY(litryn_vector_init(&kept, w->bytes.allocator, sizeof(litryn_layout_unit),
                           _Alignof(litryn_layout_unit)));
    const litryn_result r = rule_keep(v, i, fonts, &kept, &cut);
    *count = cut ? kept.length / 2 : 1;
    litryn_vector_destroy(&kept);
    return r;
}

static litryn_result frame_runs(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                const litryn_glyph_geometry_page *page, size_t p, size_t rule)
{
    size_t draw = page->first_glyph;
    const size_t draws = page->first_glyph + page->glyph_count;
    size_t glyphs = 0;
    size_t rules = 0;
    bool any = false;
    for (size_t l = page->first_line; l < page->first_line + page->line_count; ++l)
    {
        for (; draw < draws && draw_on(v, p, draw).geometry.line == l; ++draw)
        {
            ++glyphs;
        }
        /* The rule elements the page writes, which Layers counts. */
        for (; rule < v->rule_count && litryn_text_display_rule_at(v, rule).page == p &&
               litryn_text_display_rule_at(v, rule).line == l;
             ++rule)
        {
            size_t elements = 0;
            TRY(rule_elements(w, v, rule, fonts, &elements));
            rules += elements;
        }
        const size_t next = l + 1;
        if (next < page->first_line + page->line_count && w->order[next].paint == w->order[l].paint)
        {
            continue;
        }
        if (glyphs || rules)
        {
            TRY(literal(w, any ? " " : " data-frames=\""));
            TRY(integer(w, w->order[l].paint));
            TRY(literal(w, ":"));
            TRY(integer(w, glyphs));
            TRY(literal(w, ":"));
            TRY(integer(w, rules));
            any = true;
        }
        glyphs = rules = 0;
    }
    return any ? literal(w, "\"") : LITRYN_OK;
}

/* One `paint:source` pair per paint a frame's own layer adds on this page (its box's fill and
 * stroke, its column rules, its paragraph boxes), in stream order, from the page's first graphic
 * `next`: what Layers' Hide takes with the frame's text. Editor section only, as frame_runs. */
static litryn_result frame_paints(writer *w, size_t p, size_t next)
{
    bool any = false;
    size_t last_frame = 0, last_source = SIZE_MAX;
    for (; next < w->graphic_count && w->graphics[next].page == p; ++next)
    {
        const litryn_text_svg_graphic *g = &w->graphics[next];
        if (!g->frame || g->op != LITRYN_TEXT_SVG_PAINT ||
            (g->frame == last_frame && g->source == last_source))
        {
            continue;
        }
        TRY(literal(w, any ? " " : " data-frame-paints=\""));
        TRY(integer(w, g->frame - 1));
        TRY(literal(w, ":"));
        TRY(integer(w, g->source));
        last_frame = g->frame;
        last_source = g->source;
        any = true;
    }
    return any ? literal(w, "\"") : LITRYN_OK;
}

/* Line `line`'s draws from draw k, read one by one. */
static line_head head_scan(const litryn_text_display_view *v, size_t p, size_t k, size_t end,
                           size_t line)
{
    line_head h = {.first = k,
                   .line = line,
                   .x = INT64_MAX,
                   .y = INT64_MAX,
                   .right = INT64_MIN,
                   .bottom = INT64_MIN,
                   .cluster = SIZE_MAX,
                   .logical = SIZE_MAX};
    for (; k < end; ++k)
    {
        const litryn_text_draw d = draw_on(v, p, k);
        const litryn_glyph_geometry_glyph *g = &d.geometry;
        if (g->line != line)
        {
            break;
        }
        const size_t start = cluster_on(v, p, g->cluster).logical_start;
        h.x = g->inline_origin < h.x ? g->inline_origin : h.x;
        h.y = g->block_origin < h.y ? g->block_origin : h.y;
        h.right = g->inline_origin > h.right ? g->inline_origin : h.right;
        h.bottom = g->block_origin > h.bottom ? g->block_origin : h.bottom;
        h.cluster = g->cluster < h.cluster ? g->cluster : h.cluster;
        h.logical = start < h.logical ? start : h.logical;
        h.shaded = h.shaded || style_on(v, p, d.style).gradient;
    }
    h.end = k;
    return h;
}

/* Line `line`'s draws from draw k as `was` gives them relative to its first draw, when the page
 * holds them so (that many draws of the line, and no more): false otherwise. */
static bool head_moved(const litryn_text_display_view *v, size_t p, size_t k, size_t end,
                       size_t line, const litryn_text_svg_line_head *was, line_head *out)
{
    if (!was->draws || was->shaded || was->draws > end - k)
    {
        return false;
    }
    const size_t after = k + was->draws;
    if (draw_on(v, p, after - 1).geometry.line != line ||
        (after < end && draw_on(v, p, after).geometry.line == line))
    {
        return false;
    }
    const litryn_glyph_geometry_glyph g = draw_on(v, p, k).geometry;
    const size_t start = cluster_on(v, p, g.cluster).logical_start;
    if (was->cluster > g.cluster || was->logical > start)
    {
        return false;
    }
    *out = (line_head){.first = k,
                       .end = after,
                       .line = line,
                       .x = (litryn_i64)((litryn_u64)g.inline_origin - was->x),
                       .y = (litryn_i64)((litryn_u64)g.block_origin - was->y),
                       .right = (litryn_i64)((litryn_u64)g.inline_origin + was->right),
                       .bottom = (litryn_i64)((litryn_u64)g.block_origin + was->bottom),
                       .cluster = g.cluster - was->cluster,
                       .logical = start - was->logical,
                       .copied = true};
    return true;
}

/* Page p's lines in draw order (w->heads), each read once for the run's bases, the page's key
 * and its glyph runs. A line the paint copies from where it last stood (litryn_text_svg_paging
 * .copies) reads its head from its first draw, its records being that line's moved whole; under
 * verify_copies every line is read draw by draw, and a copy's head must agree. Each line's head
 * is given for the next publication (line_heads). */
static litryn_result page_heads(writer *w, const litryn_text_display_view *v, size_t p)
{
    if (w->head_view == (const void *)v && w->head_page == p)
    {
        return LITRYN_OK;
    }
    w->head_view = NULL;
    w->head_count = 0;
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p), *page = &held;
    const size_t end = page->first_glyph + page->glyph_count;
    litryn_text_svg_paging *paging = w->paging;
    size_t last = SIZE_MAX;
    for (size_t k = page->first_glyph; k < end;)
    {
        const size_t line = draw_on(v, p, k).geometry.line;
        /* A page's lines follow one another in draw order, each once. */
        if (last != SIZE_MAX && line <= last)
        {
            return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        last = line;
        const litryn_text_svg_line_text *copy =
            paging && paging->copies && paging->copies[line].bytes ? &paging->copies[line] : NULL;
        line_head h;
        line_head moved;
        const bool derived = copy && head_moved(v, p, k, end, line, &copy->head, &moved);
        if (derived && !paging->verify_copies)
        {
            h = moved;
        }
        else
        {
            h = head_scan(v, p, k, end, line);
            if (derived && (moved.end != h.end || moved.x != h.x || moved.y != h.y ||
                            moved.right != h.right || moved.bottom != h.bottom ||
                            moved.cluster != h.cluster || moved.logical != h.logical || h.shaded))
            {
                return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (w->head_count == w->head_capacity)
        {
            const size_t grown = w->head_capacity ? 2 * w->head_capacity : 64;
            const size_t room =
                w->limits.storage_bytes > w->temporary_bytes
                    ? (w->limits.storage_bytes - w->temporary_bytes) / sizeof(line_head)
                    : 0;
            if (grown - w->head_capacity > room)
            {
                return w->status = LITRYN_ERROR_LIMIT;
            }
            line_head *more = NULL;
            const litryn_result made = litryn_allocate(
                w->bytes.allocator, grown * sizeof(line_head), _Alignof(line_head), (void **)&more);
            if (made != LITRYN_OK)
            {
                return w->status = made;
            }
            if (w->head_count)
            {
                memcpy(more, w->heads, w->head_count * sizeof(line_head));
            }
            litryn_deallocate(w->bytes.allocator, w->heads, w->head_capacity * sizeof(line_head),
                              _Alignof(line_head));
            w->temporary_bytes += (grown - w->head_capacity) * sizeof(line_head);
            w->heads = more;
            w->head_capacity = grown;
        }
        w->heads[w->head_count++] = h;
        if (paging && paging->line_heads)
        {
            const litryn_glyph_geometry_glyph g = draw_on(v, p, k).geometry;
            const size_t start = cluster_on(v, p, g.cluster).logical_start;
            paging->line_heads[line] = (litryn_text_svg_line_head){
                .x = (litryn_u64)g.inline_origin - (litryn_u64)h.x,
                .y = (litryn_u64)g.block_origin - (litryn_u64)h.y,
                .right = (litryn_u64)h.right - (litryn_u64)g.inline_origin,
                .bottom = (litryn_u64)h.bottom - (litryn_u64)g.block_origin,
                .cluster = g.cluster - h.cluster,
                .logical = start - h.logical,
                .draws = h.end - h.first,
                .shaded = h.shaded};
        }
        k = h.end;
    }
    w->head_view = v;
    w->head_page = p;
    return LITRYN_OK;
}

/* The head of the line whose draws start at draw k of the current page (page_heads). */
static const line_head *head_at(const writer *w, size_t k)
{
    size_t lo = 0;
    size_t hi = w->head_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (w->heads[mid].first < k)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < w->head_count && w->heads[lo].first == k ? &w->heads[lo] : NULL;
}

/* The smallest line, cluster and logical start among one run's draws, returning the run's
 * end: a run is the consecutive draws of one frame on a page (the whole page when lines
 * have no owner), read from its lines' heads (page_heads). Painted diagnostics are relative to
 * their run, so an unchanged page keeps identical bytes when earlier text of any story moves,
 * though it paints several stories. SIZE_MAX when the heads are not the page's. */
static size_t run_bases(writer *w, const litryn_text_display_view *v, size_t p, size_t first,
                        size_t bases[3])
{
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(v, p);
    const size_t end = page.first_glyph + page.glyph_count;
    bases[0] = bases[1] = bases[2] = SIZE_MAX;
    if (first >= end)
    {
        return end;
    }
    if (page_heads(w, v, p) != LITRYN_OK)
    {
        return SIZE_MAX;
    }
    const line_head *h = head_at(w, first);
    if (!h)
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return SIZE_MAX;
    }
    const litryn_text_svg_line *order = w->order;
    const unsigned paint = order ? order[h->line].paint : 0;
    const line_head *stop = w->heads + w->head_count;
    for (; h < stop; ++h)
    {
        if (order && order[h->line].paint != paint)
        {
            break;
        }
        bases[0] = h->line < bases[0] ? h->line : bases[0];
        bases[1] = h->cluster < bases[1] ? h->cluster : bases[1];
        bases[2] = h->logical < bases[2] ? h->logical : bases[2];
    }
    return h < stop ? h->first : end;
}

/* The axes a glyph's paint records carry (litryn_text_draw_style_matrix): its inline axis's image
 * and its block axis's shear (litryn_text_draw_style_shear's), a turned or leaning glyph's; all
 * zero for an upright glyph painted unmapped. */
static litryn_result paint_axes(const litryn_text_draw_style *st, int64_t inline_axis[2],
                                int64_t shear[2])
{
    int64_t axes[4];
    litryn_result status = LITRYN_OK;
    inline_axis[0] = inline_axis[1] = shear[0] = shear[1] = 0;
    if (litryn_text_draw_style_matrix(st, axes, &status))
    {
        inline_axis[0] = axes[0];
        inline_axis[1] = axes[1];
        shear[0] = axes[2] + axes[1];
        shear[1] = axes[3] - axes[0];
    }
    return status;
}

/* One glyph of a run: the fifteen draw fields in tuple-v3 order, then color, comma-separated, then
 * a turned glyph's inline axis x and y and its block axis's shear (litryn_text_draw_style_shear),
 * then a text-stroke's width (layout units), colour and join (litryn_text_draw_style), then a
 * gradient colour's place in its run's `data-gradients` (one based; zero for none, its colour then
 * the gradient's first stop). A field equal to the previous glyph's in the same run is left empty,
 * and trailing empty fields are omitted, so a glyph usually costs its glyph, x, cluster and logical
 * start. A line's first record writes the fifteen whole, the axis only when its glyph is turned,
 * the shear only when it has one and the stroke and the gradient only when it has one (zero
 * otherwise). */
enum
{
    RUN_FIELDS = 23,
    RUN_UPRIGHT_FIELDS = 15,
    RUN_TURNED_FIELDS = 17,
    RUN_SHEARED_FIELDS = 19,
    RUN_STROKED_FIELDS = 22
};

static const bool run_signed[RUN_FIELDS] = {false, false, false, true,  true,  true,  false, false,
                                            false, false, false, false, false, false, false, true,
                                            true,  true,  true,  false, false, false, false};

/* Written whole into one buffer and appended once: a glyph costs one append, not one per field and
 * separator (formatting was most of a page's paint). */
static litryn_result run_record(writer *w, const litryn_u64 fields[RUN_FIELDS],
                                litryn_u64 previous[RUN_FIELDS], bool first)
{
    size_t last = 0;
    /* A line's first record writes a turned glyph's axis whole, both parts, and a shear. */
    const bool turned = fields[RUN_UPRIGHT_FIELDS] || fields[RUN_UPRIGHT_FIELDS + 1];
    const bool sheared = fields[RUN_TURNED_FIELDS] || fields[RUN_TURNED_FIELDS + 1];
    const bool stroked = fields[RUN_SHEARED_FIELDS] != 0;
    const bool shaded = fields[RUN_STROKED_FIELDS] != 0;
    for (size_t i = 0; i < RUN_FIELDS; ++i)
    {
        const bool whole = i < RUN_UPRIGHT_FIELDS || (turned && i < RUN_TURNED_FIELDS) ||
                           (sheared && i < RUN_SHEARED_FIELDS) ||
                           (stroked && i < RUN_STROKED_FIELDS) || shaded;
        if ((first && whole) || (!first && fields[i] != previous[i]))
        {
            last = i + 1;
        }
    }
    char text[RUN_FIELDS * 22]; /* Each field: a comma, a sign and twenty digits at most. */
    size_t n = 0;
    for (size_t i = 0; i < last; ++i)
    {
        if (i)
        {
            text[n++] = ',';
        }
        if (first || fields[i] != previous[i])
        {
            /* A line's first record names an upright glyph's zero direction too, once written. */
            char digits[21];
            char *const end = digits + sizeof(digits);
            const int64_t value = (int64_t)fields[i];
            char *begin = run_signed[i] && value < 0 ? decimal(end, (litryn_u64)(-(value + 1)) + 1)
                                                     : decimal(end, fields[i]);
            if (run_signed[i] && value < 0)
            {
                *--begin = '-';
            }
            memcpy(text + n, begin, (size_t)(end - begin));
            n += (size_t)(end - begin);
        }
        previous[i] = fields[i];
    }
    for (size_t i = last; i < RUN_FIELDS; ++i)
    {
        previous[i] = first ? fields[i] : previous[i];
    }
    return litryn_text_svg_append(w, text, n);
}

/* Appends each word as unsigned LEB128: an injective encoding for a fixed sequence of words, so
 * equal keys still mean equal inputs, at a fraction of eight bytes per word (a page key holds
 * fifteen words per glyph and is retained for every page). */
static litryn_result key_words(litryn_vector *key, const litryn_u64 *words, size_t count)
{
    const size_t start = key->length;
    if (count > (SIZE_MAX - start) / 10)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    /* Grows by half, not double: every page's key shares this buffer. */
    if (count * 10 > key->capacity - start)
    {
        const size_t half = key->capacity / 2;
        const size_t grown = key->capacity > SIZE_MAX - half ? SIZE_MAX : key->capacity + half;
        const size_t need = start + count * 10;
        TRY(litryn_vector_reserve_exact(key, need > grown ? (need > 4096 ? need : 4096) : grown));
    }
    unsigned char *out = (unsigned char *)key->data + start;
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
    {
        litryn_u64 v = words[i];
        while (v >= 0x80)
        {
            out[n++] = (unsigned char)(v | 0x80);
            v >>= 7;
        }
        out[n++] = (unsigned char)v;
    }
    key->length = start + n;
    return LITRYN_OK;
}

#define KEY(...) \
    do \
    { \
        const litryn_u64 values_[] = {__VA_ARGS__}; \
        TRY(key_words(key, values_, sizeof(values_) / sizeof(values_[0]))); \
    } while (0)

/* An ink by its values (LANGUAGE §5): what data-ink writes. */
static litryn_result key_ink(litryn_vector *key, const litryn_ink *ink)
{
    KEY(ink->space, ink->flags, ink->spot, ink->value[0], ink->value[1], ink->value[2],
        ink->value[3]);
    return LITRYN_OK;
}

/* Gradient `index` (plus one) of the view by its form and stops, after `mark` unless zero. */
static litryn_result key_gradient(litryn_vector *key, const litryn_text_display_view *v,
                                  litryn_u32 index, litryn_u64 mark)
{
    const litryn_gradient *gr = &v->gradients[index - 1];
    const litryn_gradient_stop *stop = NULL;
    size_t count = 0;
    if (!litryn_stop_table_gradient(v->stops, gr->stops, &stop, &count) || count != gr->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (mark)
    {
        KEY(mark);
    }
    KEY(count, gr->radial, gr->angle.negative, gr->angle.numerator, gr->angle.denominator);
    for (size_t k = 0; k < count; ++k)
    {
        KEY(stop[k].rgb, stop[k].at.numerator, stop[k].at.denominator);
        TRY(key_ink(key, &stop[k].ink));
    }
    return LITRYN_OK;
}

/* A path by its values: a segment has padding and unused points, so its bytes are no key. */
static litryn_result key_path(litryn_vector *key, const litryn_path_segment *path, size_t count)
{
    static const unsigned points[] = {1, 1, 2, 3, 0};
    for (size_t i = 0; i < count; ++i)
    {
        KEY(path[i].verb);
        for (unsigned k = 0; k < points[path[i].verb]; ++k)
        {
            KEY((litryn_u64)path[i].x[k], (litryn_u64)path[i].y[k]);
        }
    }
    return LITRYN_OK;
}

/* Every input of a page's paint element, as explicit fields; see text_svg.h. The list
 * must follow what litryn_text_svg_emit() below writes between the opening and closing page
 * element. */
/* A page's paint key: first what its glyph records do not hold (its box, its lines' paint order,
 * which splits its runs, its rules and graphics), then its glyphs, each relative to its run. */
static litryn_result page_key_rest(const litryn_text_display_view *v,
                                   const litryn_text_svg_line *order, size_t p, size_t next_graphic,
                                   size_t next_rule, const litryn_text_svg_graphic *graphics,
                                   size_t graphic_count, litryn_vector *key)
{
    const size_t start = key->length;
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p), *page = &held;
    const litryn_page_box *box = &v->page_boxes[p];
    KEY((litryn_u64)box->paper_width, (litryn_u64)box->paper_height, box->source_page,
        page->glyph_count, order != NULL, page->line_count);
    for (size_t l = page->first_line; order && l < page->first_line + page->line_count; ++l)
    {
        KEY(order[l].paint);
        if (v->gradient_count)
        {
            /* What a gradient colour of its text spans: its frame's box
             * (litryn_text_svg_text_shade_find). */
            KEY((litryn_u64)order[l].box[0], (litryn_u64)order[l].box[1],
                (litryn_u64)order[l].box[2], (litryn_u64)order[l].box[3]);
        }
    }
    /* A rule writes its global line, and a graphic its source index: both stay exact. */
    for (size_t i = next_rule; i < v->rule_count && litryn_text_display_rule_at(v, i).page == p;
         ++i)
    {
        const litryn_text_rule rule = litryn_text_display_rule_at(v, i), *r = &rule;
        KEY(1, r->line, r->face.value, (litryn_u64)r->inline_start, (litryn_u64)r->inline_end,
            (litryn_u64)r->baseline, (litryn_u64)r->materialized_size, r->units_per_em, r->kind,
            r->color, r->line_set, (litryn_u64)r->line_width, (litryn_u64)r->line_offset,
            (litryn_u64)r->axes[0], (litryn_u64)r->axes[1], (litryn_u64)r->axes[2],
            (litryn_u64)r->axes[3], (litryn_u64)r->place[0], (litryn_u64)r->place[1],
            (litryn_u64)r->anchor[0], (litryn_u64)r->anchor[1], r->bent);
        TRY(key_ink(key, &r->ink));
        if (r->gradient)
        {
            /* A gradient line, by its form and stops; its frame's box is keyed with its line. */
            if (r->gradient > v->gradient_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(key_gradient(key, v, r->gradient, 3));
        }
    }
    /* Graphics hold figure paints as well as model objects; only their fields matter. */
    for (size_t i = next_graphic; i < graphic_count && graphics[i].page == p; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        KEY(2, g->op, g->source, g->before_line - page->first_line, g->line, (litryn_u64)g->left,
            (litryn_u64)g->top, (litryn_u64)g->right, (litryn_u64)g->bottom, (litryn_u64)g->stroke,
            g->rgb[0], g->rgb[1], g->rgb[2], g->scope.figure_story, g->scope.figure);
        KEY(g->scope.object, g->scope.free);
        TRY(key_ink(key, &g->ink));
        KEY(g->overprint, g->frame);
        const litryn_text_svg_image *im = &g->image;
        KEY(im->encoded != NULL, im->bytes, im->width, im->height);
        KEY(im->format, im->pdf_page, im->pdf_box, strlen(im->name));
        TRY(litryn_vector_append(key, im->name, strlen(im->name)));
        if (im->interpolate)
        {
            KEY(UINT64_C(0x736d6f6f7468)); /* "smooth" */
        }
        KEY(g->cap, g->join, g->align, g->dash_count, g->head, g->even_odd, (litryn_u64)g->miter);
        for (size_t k = 0; k < g->dash_count; ++k)
        {
            KEY((litryn_u64)g->dash[k]);
        }
        const litryn_text_svg_gradient *gr = &g->gradient;
        KEY(gr->count, gr->radial, gr->angle_negative, gr->angle_numerator, gr->angle_denominator);
        KEY(gr->placed, (litryn_u64)gr->geometry[0], (litryn_u64)gr->geometry[1],
            (litryn_u64)gr->geometry[2], (litryn_u64)gr->geometry[3], (litryn_u64)gr->geometry[4],
            (litryn_u64)gr->geometry[5]);
        for (size_t k = 0; k < gr->count; ++k)
        {
            const litryn_gradient_stop *stop = &gr->stops[k];
            KEY(stop_channel(stop, 0), stop_channel(stop, 1), stop_channel(stop, 2),
                stop->at.numerator, stop->at.denominator);
            TRY(key_ink(key, &stop->ink));
        }
        if (g->path)
        {
            KEY(g->path_count);
            TRY(key_path(key, g->path, g->path_count));
        }
        KEY(g->outlined, g->outline_count);
        if (g->outline_count)
        {
            TRY(key_path(key, g->outline, g->outline_count));
        }
        if (g->op == LITRYN_TEXT_SVG_OPEN)
        {
            const litryn_text_svg_scope *o = &g->scope;
            KEY((litryn_u64)o->matrix.a, (litryn_u64)o->matrix.b, (litryn_u64)o->matrix.c,
                (litryn_u64)o->matrix.d, (litryn_u64)o->matrix.e, (litryn_u64)o->matrix.f,
                o->clipped, o->clip_count, o->mask, (litryn_u64)o->opacity, o->clip_even_odd);
            if (o->blend || o->isolated)
            {
                KEY(UINT64_C(0x626c656e64), o->blend, o->isolated); /* "blend" */
            }
            if (o->clip_count)
            {
                TRY(key_path(key, o->clip, o->clip_count));
            }
        }
        if (im->encoded)
        {
            /* The digest identifies the admitted resource, as it does for its owner. */
            TRY(litryn_vector_append(key, im->digest, sizeof(im->digest)));
            for (size_t k = 0; k < 4; ++k)
            {
                KEY((litryn_u64)im->clip[k], (litryn_u64)im->image[k]);
            }
        }
    }
    /* Its length closes it: a retained page whose glyph key follows this part is compared to it
     * as a prefix, which one graphic fewer (a page tree object deleted) must not pass as. */
    KEY(3, (litryn_u64)(key->length - start));
    return LITRYN_OK;
}

/* A page's glyph key, a line at a time: each line's header (its place on the page, its line,
 * smallest x, y, cluster and logical start relative to its frame run's bases), then its glyphs
 * relative to the header, exactly the inputs of its glyph run records. A line with a copy takes the
 * copy's key for its glyphs. */
static litryn_result page_key_glyphs(writer *w, const litryn_text_display_view *v, size_t p,
                                     litryn_vector *key)
{
    const litryn_text_svg_paging *paging = w->paging;
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p), *page = &held;
    size_t bases[3] = {0};
    size_t run_end = page->first_glyph;
    const size_t end = page->first_glyph + page->glyph_count;
    TRY(page_heads(w, v, p));
    for (size_t i = page->first_glyph; i < end;)
    {
        if (i == run_end)
        {
            run_end = run_bases(w, v, p, i, bases);
            TRY(run_end == SIZE_MAX ? w->status : LITRYN_OK);
        }
        const line_head *head = head_at(w, i);
        if (!head)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t line = head->line;
        const litryn_i64 x = head->x;
        const litryn_i64 y = head->y;
        const size_t cluster = head->cluster;
        const size_t logical = head->logical;
        const size_t j = head->end;
        /* Its place on the page too: an equal key then has each line where the retained page had
         * it, so a referred page's lines keep their places in its paint (paint_lines). */
        KEY(line - page->first_line, line - bases[0], (litryn_u64)x, (litryn_u64)y,
            cluster - bases[1], logical - bases[2]);
        const size_t started = key->length;
        const litryn_text_svg_line_text *copy =
            paging && paging->copies ? &paging->copies[line] : NULL;
        if (copy && copy->key && !paging->verify_copies)
        {
            TRY(litryn_vector_append(key, copy->key, copy->key_length));
        }
        else
        {
            for (size_t k = i; k < j; ++k)
            {
                const litryn_text_draw d = draw_on(v, p, k);
                const litryn_glyph_geometry_glyph *g = &d.geometry;
                const litryn_text_display_cluster c = cluster_on(v, p, g->cluster);
                const litryn_text_draw_style st = style_on(v, p, d.style);
                int64_t axis[2], shear[2];
                TRY(paint_axes(&st, axis, shear));
                const bool turned = axis[0] || axis[1];
                const bool sheared = turned && (shear[0] || shear[1]);
                KEY(g->face.value, g->glyph, (litryn_u64)(g->inline_origin - x),
                    (litryn_u64)(g->block_origin - y), (litryn_u64)st.materialized_size,
                    st.size.absolute.numerator, st.size.absolute.denominator, st.units_per_em,
                    g->horizontal_scale_numerator, g->horizontal_scale_denominator,
                    g->cluster - cluster, c.logical_start - logical, c.logical_length,
                    st.color | (turned ? UINT64_C(1) << 63 : 0) |
                        (sheared ? UINT64_C(1) << 62 : 0) |
                        (st.stroke_width ? UINT64_C(1) << 61 : 0) |
                        (st.gradient ? UINT64_C(1) << 60 : 0));
                if (turned)
                {
                    /* A turned glyph's inline axis, marked in its colour's top bit, and the
                     * shear of its block axis where it has one, marked in the next. */
                    KEY((litryn_u64)axis[0], (litryn_u64)axis[1]);
                }
                if (sheared)
                {
                    KEY((litryn_u64)shear[0], (litryn_u64)shear[1]);
                }
                if (st.stroke_width)
                {
                    /* A text-stroke, marked in the third. */
                    KEY((litryn_u64)st.stroke_width, st.stroke_color, st.stroke_join);
                }
                if (st.gradient)
                {
                    /* A gradient colour, marked in the fourth, by its form and stops. */
                    if (st.gradient > v->gradient_count)
                    {
                        return LITRYN_ERROR_INVALID_ARGUMENT;
                    }
                    TRY(key_gradient(key, v, st.gradient, 0));
                }
            }
            if (copy && copy->key && paging->verify_copies &&
                (copy->key_length != key->length - started ||
                 memcmp(copy->key, (const unsigned char *)key->data + started, copy->key_length)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        if (paging && paging->line_keys)
        {
            paging->line_keys[2 * line] = started;
            paging->line_keys[2 * line + 1] = key->length;
        }
        i = j;
    }
    return LITRYN_OK;
}

#undef KEY

/* First uses of each complete range leave the first-use order of the whole
 * display unchanged. Disordered pages still walk by individual draw. */
typedef struct glyph_walk
{
    const litryn_text_display_view *v;
    size_t page, k, draw;
    bool started, by_draw;
    glyph_range range;
} glyph_walk;

static bool walk_next(glyph_walk *g, litryn_u64 *face, litryn_u32 *glyph)
{
    const litryn_text_display_view *v = g->v;
    if (!g->started)
    {
        g->started = true;
        size_t expected = 0;
        for (size_t p = 0; p < v->page_count && !g->by_draw; ++p)
        {
            const litryn_text_display_page_records *r = litryn_text_display_records_at(v, p);
            g->by_draw = r->first_draw != expected || r->draw_count > v->draw_count - expected;
            expected += g->by_draw ? 0 : r->draw_count;
        }
        g->by_draw = g->by_draw || expected != v->draw_count;
        g->page = 0;
    }
    if (g->by_draw)
    {
        if (g->draw >= v->draw_count)
        {
            return false;
        }
        const litryn_text_display_page_records *r =
            litryn_text_display_seek(v, &g->page, g->draw, 1);
        const litryn_text_draw d = litryn_text_display_page_draw(r, g->draw - r->first_draw);
        ++g->draw;
        *face = d.geometry.face.value;
        *glyph = d.geometry.glyph;
        return true;
    }
    for (; g->page < v->page_count; ++g->page, g->draw = 0)
    {
        const litryn_text_display_page_records *r = litryn_text_display_records_at(v, g->page);
        if (g->draw < r->draw_count)
        {
            if (!g->k)
            {
                g->range = glyphs_from(r, g->draw);
            }
            if (g->range.uses)
            {
                *face = g->range.uses[g->k] >> 32;
                *glyph = (litryn_u32)(g->range.uses[g->k] & UINT32_MAX);
            }
            else
            {
                const litryn_text_draw d = litryn_text_display_page_draw(r, g->draw + g->k);
                *face = d.geometry.face.value;
                *glyph = d.geometry.glyph;
            }
            if (++g->k == g->range.count)
            {
                g->draw += g->range.draws;
                g->k = 0;
            }
            return true;
        }
    }
    return false;
}

/* A line's records written from `started` on: their span recorded, and under verify_copies the
 * text its copy gives checked against them. */
static litryn_result line_done(writer *w, size_t line, size_t started, bool shaded)
{
    litryn_text_svg_paging *paging = w->paging;
    if (!paging)
    {
        return w->status;
    }
    const size_t length = w->bytes.length - started;
    /* A line of gradient text names its run's shades by place: always written, never compared. */
    const litryn_text_svg_line_text *copy =
        paging->copies && !shaded ? &paging->copies[line] : NULL;
    if (copy && copy->bytes && paging->verify_copies &&
        (copy->length != length ||
         memcmp(copy->bytes, (const unsigned char *)w->bytes.data + started, length)))
    {
        return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (paging->line_texts)
    {
        paging->line_texts[2 * line] = w->taken + started;
        paging->line_texts[2 * line + 1] = w->taken + w->bytes.length;
    }
    return w->status;
}

/* The shades a glyph run's gradient text fills with (LANGUAGE §5), when it has any:
 * ` data-gradients="…"`, each shade once in first-use order, `;` between them, a shade being its
 * form (0 linear, 1 radial), its geometry in page inches as the SVG gradient's (x1 y1 x2 y2, or
 * cx cy r), its stop count and each stop's offset and #rrggbb, space-separated. A glyph names
 * its shade by place, one based. */
static litryn_result run_gradients(writer *w, const litryn_text_display_view *v, size_t p,
                                   size_t first, size_t end)
{
    const size_t run = w->text_shade_runs;
    size_t count = 0;
    /* Only a line holding gradient text names a shade (page_heads). */
    const line_head *h = head_at(w, first);
    if (!h)
    {
        return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = first; k < end; ++k)
    {
        if (k == h->end)
        {
            ++h;
        }
        if (!h->shaded)
        {
            k = h->end - 1;
            continue;
        }
        const litryn_text_draw d = draw_on(v, p, k);
        const litryn_text_draw_style st = style_on(v, p, d.style);
        if (!st.gradient)
        {
            continue;
        }
        size_t at = 0;
        TRY(litryn_text_svg_text_shade_find(w, v, st.gradient, d.geometry.line, &at));
        text_shade *t = &w->text_shades[at];
        if (t->run == run)
        {
            continue;
        }
        t->run = run;
        t->position = ++count;
        TRY(literal(w, count == 1 ? "\" data-gradients=\"" : ";"));
        double geometry[6];
        litryn_text_svg_gradient_geometry(&t->g,
                                          geometry); /* The text's own: a circle, if radial. */
        const bool radial = t->g.gradient.radial;
        TRY(literal(w, radial ? "1" : "0"));
        for (size_t i = 0; i < (radial ? 3u : 4u); ++i)
        {
            TRY(literal(w, " "));
            TRY(number(w, geometry[i]));
        }
        TRY(literal(w, " "));
        TRY(integer(w, t->g.gradient.count));
        static const char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < t->g.gradient.count; ++i)
        {
            TRY(literal(w, " "));
            TRY(number(w, gradient_at(&t->g.gradient, i)));
            char color[8] = {' ', '#'};
            for (size_t c = 0; c < 3; ++c)
            {
                const unsigned channel = stop_channel(&t->g.gradient.stops[i], c);
                color[2 + 2 * c] = hex[channel >> 4];
                color[3 + 2 * c] = hex[channel & 15];
            }
            TRY(litryn_text_svg_append(w, color, 8));
        }
    }
    w->text_shade_runs += count != 0;
    return LITRYN_OK;
}

/* One glyph run of the editor's paint (OUTPUT, Glyph runs) from draw `first`, its lines
 * whole: `<g data-lines="headers" data-glyphs="lines"/>`. A line's header is its line, smallest
 * cluster and logical start relative to its frame run's bases and its smallest x and y; its records
 * are relative to its header, each field equal to the previous record's in the line left empty,
 * so a line's text is the same wherever the line stands. The run ends after a line with a strike
 * rule, before a line a graphic stands before, or at the page's end; a frame's run of lines
 * ending within it moves *frame_end and bases on, a line's header being relative to its own.
 * *end is the draw after the run, *last its last line. */
static litryn_result glyph_run(writer *w, const litryn_text_display_view *v, size_t p,
                               const litryn_glyph_geometry_page *page, size_t first,
                               size_t *frame_end, size_t bases[3], size_t next_rule,
                               size_t next_graphic, size_t *end, size_t *last)
{
    const size_t stop = page->first_glyph + page->glyph_count;
    TRY(page_heads(w, v, p));
    TRY(literal(w, "<g data-lines=\""));
    size_t i = first;
    size_t line = draw_on(v, p, first).geometry.line;
    for (bool more = true; more;)
    {
        const line_head *head = head_at(w, i);
        if (!head || head->line != line)
        {
            return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (i != first)
        {
            TRY(literal(w, ";"));
        }
        if (i == *frame_end)
        {
            *frame_end = run_bases(w, v, p, i, bases);
            TRY(*frame_end == SIZE_MAX ? w->status : LITRYN_OK);
        }
        TRY(integer(w, line - bases[0]));
        TRY(literal(w, ","));
        TRY(signed_integer(w, head->x));
        TRY(literal(w, ","));
        TRY(signed_integer(w, head->y));
        TRY(literal(w, ","));
        TRY(integer(w, head->cluster - bases[1]));
        TRY(literal(w, ","));
        TRY(integer(w, head->logical - bases[2]));
        *last = line;
        i = head->end;
        more = i < stop;
        if (more)
        {
            const size_t next = draw_on(v, p, i).geometry.line;
            /* A strike rule after this line, or a graphic before the next, ends the run. */
            for (size_t k = next_rule;
                 more && k < v->rule_count && litryn_text_display_rule_at(v, k).page == p &&
                 litryn_text_display_rule_at(v, k).line <= line;
                 ++k)
            {
                more = false;
            }
            if (more && next_graphic < w->graphic_count && w->graphics[next_graphic].page == p &&
                w->graphics[next_graphic].before_line <= next)
            {
                more = false;
            }
            line = next;
        }
    }
    *end = i;
    TRY(run_gradients(w, v, p, first, *end));
    TRY(literal(w, "\" data-glyphs=\""));
    litryn_u64 previous[RUN_FIELDS] = {0};
    litryn_i64 x = 0;
    litryn_i64 y = 0;
    size_t cluster = 0;
    size_t logical = 0;
    size_t current = SIZE_MAX;
    size_t started = 0;  /* Where the current line's records start in the output. */
    bool shaded = false; /* Whether the current line holds gradient text. */
    litryn_text_svg_paging *paging = w->paging;
    for (size_t k = first; k < *end; ++k)
    {
        const litryn_text_draw d = draw_on(v, p, k);
        const litryn_glyph_geometry_glyph *g = &d.geometry;
        const bool starts = g->line != current;
        if (starts)
        {
            const line_head *head = head_at(w, k);
            if (!head || head->line != g->line || head->end > *end)
            {
                return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* The line's smallest values again: its header's. */
            x = head->x;
            y = head->y;
            cluster = head->cluster;
            logical = head->logical;
            if (current != SIZE_MAX)
            {
                TRY(line_done(w, current, started, shaded));
                TRY(literal(w, "|"));
            }
            current = g->line;
            started = w->bytes.length;
            shaded = head->shaded;
            /* A line moved here keeps its text: written as it was, the records skipped. Its
             * glyphs refuse as written ones would: moved alike, their transforms differ from
             * those it was written with by their places alone, which its extent bounds. */
            const litryn_text_svg_line_text *copy =
                paging && paging->copies && !shaded ? &paging->copies[g->line] : NULL;
            if (copy && copy->bytes && !paging->verify_copies)
            {
                TRY(litryn_text_svg_append(w, (const char *)copy->bytes, copy->length));
                if (head->copied)
                {
                    const litryn_layout_unit corners[4] = {head->x, head->y, head->right,
                                                           head->bottom};
                    for (size_t e = 0; e < 4; ++e)
                    {
                        const double at = (double)corners[e] / 4294967296.0;
                        if (at < -1000000 || at > 1000000)
                        {
                            return w->status = LITRYN_ERROR_LIMIT;
                        }
                    }
                }
                else
                {
                    double transform[6];
                    for (size_t m = k; m < head->end; ++m)
                    {
                        const litryn_text_draw e = draw_on(v, p, m);
                        const litryn_text_draw_style est = style_on(v, p, e.style);
                        TRY(litryn_text_svg_transform(&e, &est, transform));
                    }
                }
                w->work.glyphs += head->end - k;
                ++paging->copied_lines;
                k = head->end - 1;
                continue;
            }
        }
        else
        {
            TRY(literal(w, ";"));
        }
        const litryn_text_draw_style st = style_on(v, p, d.style);
        const litryn_text_display_cluster c = cluster_on(v, p, g->cluster);
        int64_t axis[2], shear[2];
        TRY(paint_axes(&st, axis, shear));
        double transform[6];
        TRY(litryn_text_svg_transform(&d, &st, transform));
        litryn_u64 fields[RUN_FIELDS] = {0,
                                         g->face.value,
                                         g->glyph,
                                         (litryn_u64)(g->inline_origin - x),
                                         (litryn_u64)(g->block_origin - y),
                                         (litryn_u64)st.materialized_size,
                                         st.size.absolute.numerator,
                                         st.size.absolute.denominator,
                                         st.units_per_em,
                                         g->horizontal_scale_numerator,
                                         g->horizontal_scale_denominator,
                                         g->cluster - cluster,
                                         c.logical_start - logical,
                                         c.logical_length,
                                         st.color,
                                         (litryn_u64)axis[0],
                                         (litryn_u64)axis[1],
                                         (litryn_u64)shear[0],
                                         (litryn_u64)shear[1],
                                         (litryn_u64)st.stroke_width,
                                         st.stroke_width ? st.stroke_color : 0,
                                         st.stroke_width ? st.stroke_join : 0,
                                         0};
        size_t shade = 0;
        if (st.gradient)
        {
            TRY(litryn_text_svg_text_shade_find(w, v, st.gradient, g->line, &shade));
            fields[RUN_STROKED_FIELDS] = w->text_shades[shade].position;
        }
        TRY(run_record(w, fields, previous, starts));
        ++w->work.glyphs;
    }
    if (current != SIZE_MAX)
    {
        TRY(line_done(w, current, started, shaded));
    }
    return literal(w, "\"/>");
}

/* The opening of page p's svg element: its paper's size in CSS pixels and in inches. */
static litryn_result page_svg_open(writer *w, const litryn_text_display_view *v, size_t p)
{
    TRY(literal(w, "<svg class=\"page\" xmlns=\"http://www.w3.org/2000/svg\" fill=\"black\" "
                   "fill-rule=\"nonzero\" width=\""));
    TRY(number(w, (double)v->page_boxes[p].paper_width / 4294967296.0 * 96));
    TRY(literal(w, "\" height=\""));
    TRY(number(w, (double)v->page_boxes[p].paper_height / 4294967296.0 * 96));
    TRY(literal(w, "\" viewBox=\"0 0 "));
    TRY(number(w, (double)v->page_boxes[p].paper_width / 4294967296.0));
    TRY(literal(w, " "));
    TRY(number(w, (double)v->page_boxes[p].paper_height / 4294967296.0));
    return literal(w, "\">");
}

/* Whether page p drawn blank (its svg empty) is `old`'s paint, which the writer then leaves as it
 * was: the bytes are written to compare and taken back. */
static litryn_result blank_same(writer *w, const litryn_text_display_view *v, size_t p,
                                const litryn_text_svg_page_retained *old, bool *same)
{
    const size_t start = w->bytes.length;
    TRY(page_svg_open(w, v, p));
    TRY(literal(w, "</svg>"));
    *same = w->bytes.length - start == old->paint_length &&
            !memcmp((const unsigned char *)w->bytes.data + start, old->paint, old->paint_length);
    w->bytes.length = start;
    return LITRYN_OK;
}

/* A page of a spread in the editor's preview (litryn_text_svg_spread_page): its role and its
 * place in CSS pixels, which the preview's style turns into margins and offsets so that the pages
 * stand side by side while each stays one section in page order. */
static litryn_result spread_attributes(writer *w, size_t p)
{
    if (p >= w->limits.spread_count || !w->limits.spreads[p].kind)
    {
        return LITRYN_OK;
    }
    const litryn_text_svg_spread_page *place = &w->limits.spreads[p];
    static const char *const kinds[] = {"", "first", "next", "last"};
    TRY(literal(w, " data-spread=\""));
    TRY(literal(w, kinds[place->kind < 4 ? place->kind : 0]));
    const char *const names[] = {
        "\" style=\"--spread-left:", "px;--spread-half:", "px;--spread-rise:", "px;--spread-tail:"};
    const litryn_layout_unit units[] = {place->left, place->half, place->rise, place->tail};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(literal(w, names[k]));
        TRY(number(w, (double)units[k] / 4294967296.0 * 96));
    }
    return literal(w, "px\"");
}

/* A file's picture placed by <use> (image_referred), in its own element: a symbol named by its
 * digest whose viewBox is its stored pixels, its bytes decided by the digest alone. */
static litryn_result image_definition(writer *w, const litryn_text_svg_image *im,
                                      litryn_vector *units)
{
    litryn_text_svg_image_unit unit = {.start = w->taken + w->bytes.length, .image = *im};
    memcpy(unit.digest, im->digest, sizeof(unit.digest));
    const char *const parts[] = {
        "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs><symbol id=\"",
        "\" viewBox=\"0 0 ",
        " ",
        "\" preserveAspectRatio=\"none\"><image width=\"",
        "\" height=\"",
        "\" style=\"image-orientation:none\" preserveAspectRatio=\"none\" href=\""};
    TRY(literal(w, parts[0]));
    TRY(image_id(w, im->digest));
    const uint32_t sizes[] = {im->width, im->height, im->width, im->height};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(literal(w, parts[k + 1]));
        TRY(integer(w, sizes[k]));
    }
    TRY(literal(w, parts[5]));
    TRY(image_href(w, im));
    TRY(literal(w, "\"/></symbol></defs></svg>"));
    unit.end = w->taken + w->bytes.length;
    return litryn_vector_append(units, &unit, 1);
}

/* Each file's picture placed by <use>, after the outline definitions, in first-use order over
 * every graphic of the publication, so retaining pages changes neither its place nor its bytes.
 * With pending pages, each retained picture no graphic places follows: a pending page's kept
 * paint may place it (PUBLISHING "Pending pages"). */
static litryn_result image_definitions(writer *w, bool pending, litryn_vector *units)
{
    TRY(litryn_text_svg_pdf_image_index(w));
    const size_t first = units->length;
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        if (image_referred(w, im) && w->image_first[i] == i)
        {
            r = image_definition(w, im, units);
        }
    }
    litryn_text_svg_pdf_image_index_release(w);
    const litryn_text_svg_paging *paging = w->paging;
    for (size_t k = 0; pending && r == LITRYN_OK && k < paging->retained_image_count; ++k)
    {
        const litryn_text_svg_image *im = &paging->retained_images[k];
        const litryn_text_svg_image_unit *made = units->data;
        bool defined = !image_referred(w, im);
        for (size_t u = first; u < units->length && !defined; ++u)
        {
            defined = !memcmp(made[u].digest, im->digest, sizeof(im->digest));
        }
        r = defined ? LITRYN_OK : image_definition(w, im, units);
    }
    return r;
}

litryn_result litryn_text_svg_emit(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw, entry *entries, size_t slots)
{
    const bool proof = w->proof_page != SIZE_MAX;
    if (proof)
    {
        const litryn_page_box *box = &v->page_boxes[w->proof_page];
        const litryn_layout_unit *media = w->bleed[w->proof_page].media;
        const double top = (double)media[0] / 4294967296.0;
        const double left = (double)media[3] / 4294967296.0;
        const double width =
            (double)box->paper_width / 4294967296.0 + left + (double)media[1] / 4294967296.0;
        const double height =
            (double)box->paper_height / 4294967296.0 + top + (double)media[2] / 4294967296.0;
        TRY(literal(w, "<svg xmlns=\"http://www.w3.org/2000/svg\" fill=\"black\" "
                       "fill-rule=\"nonzero\" width=\""));
        TRY(number(w, width * 96));
        TRY(literal(w, "\" height=\""));
        TRY(number(w, height * 96));
        TRY(literal(w, "\" viewBox=\""));
        TRY(number(w, -left));
        TRY(literal(w, " "));
        TRY(number(w, -top));
        TRY(literal(w, " "));
        TRY(number(w, width));
        TRY(literal(w, " "));
        TRY(number(w, height));
        TRY(literal(w, "\"><defs>"));
    }
    /* Outline ids in first-use order, then the paths in that order: the same bytes as
     * assigning and drawing in one pass, but the complete glyph key exists before drawing. */
    litryn_text_svg_paging *paging = proof ? NULL : w->paging;
    const size_t first_outline = w->work.outlines;
    glyph_walk walk = {.v = v};
    litryn_u64 face;
    litryn_u32 glyph;
    /* A pending page refers to paint drawn with the retained outlines, so they stay defined, in
     * their order and before any new one: with no new glyph the element is the retained one. */
    const bool pending_outlines =
        paging && paging->retained_definitions && (v->exact_pages < v->page_count || v->pending);
    for (size_t k = 0; pending_outlines && k < paging->retained_glyphs_length / 16; ++k)
    {
        litryn_u64 pair[2];
        memcpy(pair, paging->retained_glyphs + 16 * k, sizeof(pair));
        if (!litryn_font_face_id(pair[0]) ||
            litryn_font_face_id(pair[0]) > litryn_font_resources_count(v->resources) ||
            pair[1] > UINT32_MAX)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t at = slot(entries, slots, pair[0], (litryn_u32)pair[1]);
        if (entries[at].face)
        {
            continue;
        }
        if (w->work.outlines == w->limits.outlines)
        {
            return LITRYN_ERROR_LIMIT;
        }
        entries[at] = (entry){pair[0], (litryn_u32)pair[1], w->work.outlines++};
        if (paging->glyphs)
        {
            TRY(litryn_vector_append(paging->glyphs, pair, sizeof(pair)));
        }
    }
    const size_t after_retained = w->work.outlines;
    while (walk_next(&walk, &face, &glyph))
    {
        size_t at = slot(entries, slots, face, glyph);
        if (entries[at].face)
        {
            continue;
        }
        if (w->work.outlines == w->limits.outlines)
        {
            return LITRYN_ERROR_LIMIT;
        }
        entries[at] = (entry){face, glyph, w->work.outlines++};
        if (paging && paging->glyphs)
        {
            const litryn_u64 pair[2] = {face, glyph};
            TRY(litryn_vector_append(paging->glyphs, pair, sizeof(pair)));
        }
    }
    if (paging && paging->verify_copies)
    {
        /* Walk individual draws without any first-use lists. A glyph seen
         * earlier has a smaller id, a new one must be next in sequence. */
        glyph_walk all = {.v = v, .started = true, .by_draw = true};
        size_t next = after_retained;
        while (walk_next(&all, &face, &glyph))
        {
            const entry *e = &entries[slot(entries, slots, face, glyph)];
            if (!e->face || e->id > next)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            next += e->id == next;
        }
        if (next != w->work.outlines)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (paging)
    {
        paging->reused_definitions =
            paging->glyphs && paging->retained_definitions &&
            paging->retained_glyphs_length == paging->glyphs->length &&
            (!paging->glyphs->length ||
             !memcmp(paging->retained_glyphs, paging->glyphs->data, paging->glyphs->length));
    }
    if (paging && paging->reused_definitions)
    {
        if (paging->retained_segments > w->limits.segments - w->work.segments ||
            paging->retained_provider > w->draw_budget)
        {
            return LITRYN_ERROR_LIMIT;
        }
        w->work.segments += paging->retained_segments;
        w->work.empty_outlines += paging->retained_empty;
        w->draw_budget -= paging->retained_provider;
        paging->definition_segments = paging->retained_segments;
        paging->definition_empty = paging->retained_empty;
        paging->definition_provider = paging->retained_provider;
        paging->definitions[0] = w->taken + w->bytes.length;
        TRY(litryn_text_svg_append(w, (const char *)paging->retained_definitions,
                                   paging->retained_definitions_length));
        paging->definitions[1] = w->taken + w->bytes.length;
    }
    else
    {
        const size_t segments_before = w->work.segments;
        const size_t empty_before = w->work.empty_outlines;
        const int64_t budget_before = w->draw_budget;
        if (paging)
        {
            paging->definitions[0] = w->taken + w->bytes.length;
        }
        if (!proof)
        {
            TRY(literal(w, "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs>"));
        }
        size_t next = first_outline;
        walk = (glyph_walk){.v = v};
        size_t kept = 0; /* The retained outlines first, as they were assigned. */
        while (next < w->work.outlines)
        {
            if (pending_outlines && kept < paging->retained_glyphs_length / 16)
            {
                litryn_u64 pair[2];
                memcpy(pair, paging->retained_glyphs + 16 * kept++, sizeof(pair));
                face = pair[0];
                glyph = (litryn_u32)pair[1];
            }
            else if (!walk_next(&walk, &face, &glyph))
            {
                break;
            }
            size_t at = slot(entries, slots, face, glyph);
            if (entries[at].id != next)
            {
                continue;
            }
            ++next;
            TRY(literal(w, "<path id=\"g"));
            TRY(proof ? integer(w, entries[at].id) : glyph_name(w, &entries[at]));
            TRY(literal(w, "\" d=\""));
            bool empty = false;
            TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(face) - 1], glyph, &empty));
            size_t before = w->work.segments;

            litryn_result drawn = LITRYN_OK;
            bool ok = draw_face_glyph(fonts, face, glyph, draw, w, &drawn);
            TRY(drawn);
            if (w->status != LITRYN_OK)
            {
                return w->status;
            }
            if (w->draw_budget < 0)
            {
                return LITRYN_ERROR_LIMIT;
            }
            /* In the admitted glyf/CFF providers a valid empty path succeeds. False
             * is never treated as an invisible space or a successful missing glyph. */
            if (!ok)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (before == w->work.segments)
            {
                if (!empty)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                ++w->work.empty_outlines;
            }
            TRY(literal(w, "\"/>"));
        }
        TRY(literal(w, proof ? "</defs>" : "</defs></svg>"));
        if (paging)
        {
            paging->definitions[1] = w->taken + w->bytes.length;
            paging->definition_segments = w->work.segments - segments_before;
            paging->definition_empty = w->work.empty_outlines - empty_before;
            paging->definition_provider = budget_before - w->draw_budget;
        }
    }
    if (paging && paging->image_units)
    {
        w->image_refer = true;
        TRY(image_definitions(w, v->exact_pages < v->page_count || v->pending,
                              paging->image_units));
    }
    if (w->observe)
    {
        w->observe(w->observer, 2);
    }
    size_t next_graphic = 0;
    size_t next_rule = 0;
    /* Output of a display with pending pages is the editor's paged fragment alone. */
    if ((v->exact_pages < v->page_count || v->pending) && (proof || !w->paging))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p), *page = &held;
        const bool pending = !litryn_text_display_page_exact(v, p);
        if (proof && p != w->proof_page)
        {
            while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
            {
                ++next_graphic;
            }
            while (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == p)
            {
                ++next_rule;
            }
            continue;
        }
        if (!proof)
        {
            /* The page's key first: a page painted as its retained one writes that one's frame
             * attributes too. */
            bool same = false;
            bool refer = false;
            bool blank = false;
            const litryn_text_svg_page_retained *old =
                w->paging && w->paging->retained ? &w->paging->retained[p] : NULL;
            if (w->paging && pending)
            {
                /* A pending page (PUBLISHING "Pending pages") keeps the paint, frames and key it
                 * was last painted with, referred to: they describe that paint, so a later page
                 * with that very key may take it. One with none is blank. */
                refer = w->paging->refer && w->paging->reused;
                same = old && old->paint && old->key && w->paging->retained_definitions;
                blank = !same;
                /* A blank page's paint is kept with no key: referred to while it is the same. */
                if (blank && refer && old && old->paint && !old->key)
                {
                    TRY(blank_same(w, v, p, old, &same));
                }
                w->paging->blank_pages += blank;
                ++w->paging->pending_pages;
                if (w->paging->states)
                {
                    w->paging->states[p] = (unsigned char)(1u | (blank ? 2u : 0u));
                }
                w->paging->key_ends[p] = w->paging->keys->length;
            }
            else if (w->paging)
            {
                litryn_vector *keys = w->paging->keys;
                const size_t key_start = keys->length;
                TRY(page_key_rest(v, w->order, p, next_graphic, next_rule, w->graphics,
                                  w->graphic_count, keys));
                if (p < w->limits.spread_count && w->limits.spreads[p].kind)
                {
                    /* Its place in its spread is on its section, which a retained page keeps. */
                    const litryn_text_svg_spread_page *place = &w->limits.spreads[p];
                    const litryn_layout_unit units[] = {place->left, place->half, place->rise,
                                                        place->tail};
                    unsigned char bytes[2 + sizeof(units)] = {2, place->kind};
                    memcpy(bytes + 2, units, sizeof(units));
                    TRY(litryn_vector_append(keys, bytes, sizeof(bytes)));
                }
                if (w->limits.paper_set)
                {
                    /* The paper's colour is painted on the page, so it is part of its key. */
                    const unsigned char paper[4] = {1, (unsigned char)(w->limits.paper_rgb >> 16),
                                                    (unsigned char)(w->limits.paper_rgb >> 8),
                                                    (unsigned char)w->limits.paper_rgb};
                    TRY(litryn_vector_append(keys, paper, 4));
                }
                /* A page whose glyph records are the retained page's has its glyph key too: when
                 * the rest is the same, the whole key is the retained one. */
                const size_t rest = keys->length - key_start;
                refer = w->paging->refer && w->paging->reused;
                if (old && old->key && w->paging->same && w->paging->same[p] &&
                    old->key_length >= rest &&
                    !memcmp(old->key, (const unsigned char *)keys->data + key_start, rest))
                {
                    ++w->paging->keys_taken;
                    /* Referred to, the retained key stands for this one: not copied. */
                    same = refer && old->paint;
                    if (!same)
                    {
                        TRY(litryn_vector_append(keys, old->key + rest, old->key_length - rest));
                    }
                }
                else
                {
                    TRY(page_key_glyphs(w, v, p, keys));
                }
                same = same || (old && old->paint && old->key &&
                                old->key_length == keys->length - key_start &&
                                !memcmp(old->key, (const unsigned char *)keys->data + key_start,
                                        old->key_length));
                if (same && refer)
                {
                    keys->length = key_start;
                }
                w->paging->key_ends[p] = keys->length;
            }
            TRY(literal(w, "<section data-page=\""));
            TRY(integer(w, p));
            TRY(literal(w, "\" data-resource=\""));
            TRY(integer(w, v->resource_namespace));
            TRY(literal(w, "\""));
            TRY(spread_attributes(w, p));
            if (w->order && same && old->frames)
            {
                TRY(litryn_text_svg_append(w, (const char *)old->frames, old->frames_length));
            }
            else if (w->order && !pending)
            {
                const size_t frames_start = w->bytes.length;
                TRY(frame_runs(w, v, fonts, page, p, next_rule));
                TRY(frame_paints(w, p, next_graphic));
                if (w->paging && w->paging->frames)
                {
                    TRY(litryn_vector_append(w->paging->frames,
                                             (const unsigned char *)w->bytes.data + frames_start,
                                             w->bytes.length - frames_start));
                }
            }
            if (w->paging && w->paging->frames_ends)
            {
                w->paging->frames_ends[p] = w->paging->frames->length;
            }
            TRY(literal(w, ">"));
            if (w->paging)
            {
                w->paging->spans[2 * p] = w->taken + w->bytes.length;
                if (same)
                {
                    if (!refer)
                    {
                        TRY(litryn_text_svg_append(w, (const char *)old->paint, old->paint_length));
                    }
                    ++w->paging->reused_pages;
                    if (w->paging->reused)
                    {
                        w->paging->reused[p] = true;
                    }
                    w->work.glyphs += page->glyph_count;
                    while (next_rule < v->rule_count &&
                           litryn_text_display_rule_at(v, next_rule).page == p)
                    {
                        ++next_rule;
                        ++w->work.rules;
                    }
                    while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
                    {
                        w->work.graphics += w->graphics[next_graphic].op == LITRYN_TEXT_SVG_PAINT;
                        ++next_graphic;
                    }
                    goto painted;
                }
            }
            if (pending)
            {
                while (next_rule < v->rule_count &&
                       litryn_text_display_rule_at(v, next_rule).page == p)
                {
                    ++next_rule;
                }
                while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
                {
                    ++next_graphic;
                }
                if (blank)
                {
                    TRY(page_svg_open(w, v, p));
                    TRY(literal(w, "</svg>"));
                }
                goto painted;
            }
            TRY(page_svg_open(w, v, p));
        }
        /* Diagnostic line/cluster/logical-start values are page-relative: an
         * earlier insertion shifts document positions without changing this
         * page's paint, so its bytes stay identical across publications. */
        size_t bases[3] = {0};
        size_t run_end = page->first_glyph;
        const bool runs = w->limits.glyph_runs && !proof;
        w->clip_ordinal = w->mask_ordinal = w->gradient_ordinal = 0;
        TRY(svg_mask_regions(w, v, p, next_graphic));
        if (v->page_boxes[p].source_page)
        {
            TRY(literal(w, "<rect class=\"paper\" x=\"0\" y=\"0\" width=\""));
            TRY(number(w, (double)v->page_boxes[p].paper_width / 4294967296.0));
            TRY(literal(w, "\" height=\""));
            TRY(number(w, (double)v->page_boxes[p].paper_height / 4294967296.0));
            if (w->limits.paper_set)
            {
                char paper[32];
                snprintf(paper, sizeof(paper), "\" fill=\"#%06x\"",
                         (unsigned)(w->limits.paper_rgb & 0xffffffu));
                TRY(literal(w, paper));
                TRY(literal(w, " pointer-events=\"none\"/>"));
            }
            else
            {
                TRY(literal(w, "\" fill=\"white\" pointer-events=\"none\"/>"));
            }
        }
        for (size_t i = page->first_glyph; i < page->first_glyph + page->glyph_count; ++i)
        {
            if (i == run_end)
            {
                run_end = run_bases(w, v, p, i, bases);
                TRY(run_end == SIZE_MAX ? w->status : LITRYN_OK);
            }
            const litryn_text_draw drawn = draw_on(v, p, i);
            const litryn_text_draw *d = &drawn;
            const litryn_glyph_geometry_glyph *g = &d->geometry;
            const litryn_text_draw_style st = style_on(v, p, d->style);
            const litryn_text_display_cluster cluster = cluster_on(v, p, g->cluster);
            while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p &&
                   w->graphics[next_graphic].before_line <= g->line)
            {
                TRY(graphic(w, &w->graphics[next_graphic++]));
            }
            double transform[6];
            TRY(litryn_text_svg_transform(d, &st, transform));
            if (runs)
            {
                /* The run's records are written whole, from its headers on. */
                size_t after;
                size_t last;
                TRY(glyph_run(w, v, p, page, i, &run_end, bases, next_rule, next_graphic, &after,
                              &last));
                TRY(litryn_text_svg_rules_through(w, v, fonts, p, last, &next_rule));
                i = after - 1;
                continue;
            }
            size_t at = slot(entries, slots, g->face.value, g->glyph);
            TRY(literal(w, "<use href=\"#g"));
            TRY(proof ? integer(w, entries[at].id) : glyph_name(w, &entries[at]));
            TRY(literal(w, "\" data-draw=\"3 "));
            TRY(integer(w, g->line - bases[0]));
            TRY(literal(w, " "));
            TRY(integer(w, g->face.value));
            TRY(literal(w, " "));
            TRY(integer(w, g->glyph));
            TRY(literal(w, " "));
            TRY(signed_integer(w, g->inline_origin));
            TRY(literal(w, " "));
            TRY(signed_integer(w, g->block_origin));
            TRY(literal(w, " "));
            TRY(signed_integer(w, st.materialized_size));
            TRY(literal(w, " "));
            TRY(integer(w, st.size.absolute.numerator));
            TRY(literal(w, " "));
            TRY(integer(w, st.size.absolute.denominator));
            TRY(literal(w, " "));
            TRY(integer(w, st.units_per_em));
            TRY(literal(w, " "));
            TRY(integer(w, g->horizontal_scale_numerator));
            TRY(literal(w, " "));
            TRY(integer(w, g->horizontal_scale_denominator));
            TRY(literal(w, " "));
            TRY(integer(w, g->cluster - bases[1]));
            TRY(literal(w, " "));
            TRY(integer(w, cluster.logical_start - bases[2]));
            TRY(literal(w, " "));
            TRY(integer(w, cluster.logical_length));
            int64_t axis[2], shear[2];
            TRY(paint_axes(&st, axis, shear));
            const bool turned = axis[0] || axis[1];
            if (turned)
            {
                /* A turned or leaning glyph's inline axis, and its block axis's shear where it has
                 * one (LANGUAGE §6). */
                TRY(literal(w, " "));
                TRY(signed_integer(w, axis[0]));
                TRY(literal(w, " "));
                TRY(signed_integer(w, axis[1]));
                if (shear[0] || shear[1])
                {
                    TRY(literal(w, " "));
                    TRY(signed_integer(w, shear[0]));
                    TRY(literal(w, " "));
                    TRY(signed_integer(w, shear[1]));
                }
            }
            TRY(literal(w, "\" transform=\"matrix("));
            TRY(number(w, transform[0]));
            if (turned)
            {
                TRY(literal(w, " "));
                TRY(number(w, transform[1]));
                TRY(literal(w, " "));
                TRY(number(w, transform[2]));
                TRY(literal(w, " "));
            }
            else
            {
                TRY(literal(w, " 0 0 "));
            }
            TRY(number(w, transform[3]));
            TRY(literal(w, " "));
            TRY(number(w, transform[4]));
            TRY(literal(w, " "));
            TRY(number(w, transform[5]));
            TRY(literal(w, ")\""));
            bool inked = true;
            if (st.gradient)
            {
                TRY(glyph_inked(fonts, d, &inked));
            }
            if (st.gradient)
            {
                /* Gradient text (LANGUAGE §5): the glyph's place, unfilled, then its outline in
                 * page coordinates filled with its frame's span of the gradient, defined once a
                 * page (a gradient in user space under the glyph's own matrix would be the
                 * glyph's). */
                TRY(literal(w, " fill=\"none\"/>"));
                TRY(inked ? svg_text_gradient(w, v, fonts, draw, d, &st, transform, p) : LITRYN_OK);
            }
            else
            {
                TRY(svg_fill(w, st.color));
                TRY(svg_ink(w, &st.ink, st.ink.flags & LITRYN_INK_OVERPRINT));
                TRY(literal(w, "/>"));
            }
            bool stroked = false;
            TRY(glyph_stroked(fonts, d, &st, &stroked));
            if (stroked)
            {
                TRY(svg_text_stroke(w, fonts, draw, d, &st, transform,
                                    st.stroke_ink.flags & LITRYN_INK_OVERPRINT));
            }
            ++w->work.glyphs;
            if (i + 1 == page->first_glyph + page->glyph_count ||
                draw_on(v, p, i + 1).geometry.line != g->line)
            {
                TRY(litryn_text_svg_rules_through(w, v, fonts, p, g->line, &next_rule));
            }
        }
        if (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == p)
        {
            TRY(literal(w, "/Artifact BMC\n"));
            TRY(litryn_text_svg_rules_through(w, v, fonts, p, SIZE_MAX, &next_rule));
            TRY(literal(w, "EMC\n"));
        }
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
        {
            TRY(graphic(w, &w->graphics[next_graphic++]));
        }
        TRY(literal(w, "</svg>"));
    painted:
        if (w->paging)
        {
            w->paging->spans[2 * p + 1] = w->taken + w->bytes.length;
            /* Offered whole, so the output never holds every page's paint at once. */
            const size_t start = w->paging->spans[2 * p] - w->taken;
            if (w->paging->take && w->bytes.length > start &&
                w->paging->take(w->paging->take_user, p,
                                (const unsigned char *)w->bytes.data + start,
                                w->bytes.length - start))
            {
                w->taken += w->bytes.length - start;
                w->bytes.length = start;
            }
        }
        if (!proof && page->overfull)
        {
            TRY(literal(w, "<p>Native overfull page; overflow remains visible.</p>"));
        }
        if (!proof)
        {
            TRY(literal(w, "</section>"));
        }
    }
    if (!v->page_count)
    {
        TRY(literal(w, "<p>No laid-out content</p>"));
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_numbers(writer *w, const double *values, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(number(w, values[i]));
        TRY(literal(w, " "));
    }
    return LITRYN_OK;
}

static bool image_same(const litryn_text_svg_image *a, const litryn_text_svg_image *b)
{
    return a->format == b->format && a->interpolate == b->interpolate && a->bytes == b->bytes &&
           !memcmp(a->digest, b->digest, sizeof(a->digest)) && a->pdf_page == b->pdf_page &&
           a->pdf_box == b->pdf_box;
}

/* Each graphic's first graphic showing the same image (writer.image_first), found by a table
 * keyed by the image's digest: one image XObject however often it is placed. */
litryn_result litryn_text_svg_pdf_image_index(writer *w)
{
    w->image_first = NULL;
    if (!w->graphic_count)
    {
        return LITRYN_OK;
    }
    size_t slots = 16;
    while (slots < w->graphic_count * 2 && slots <= SIZE_MAX / 4 / sizeof(size_t))
    {
        slots *= 2;
    }
    if (slots < w->graphic_count * 2 || w->graphic_count > SIZE_MAX / sizeof(size_t) - slots ||
        (w->graphic_count + slots) * sizeof(size_t) > w->limits.storage_bytes - w->temporary_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t bytes = (w->graphic_count + slots) * sizeof(size_t);
    TRY(litryn_allocate(w->bytes.allocator, bytes, _Alignof(size_t), (void **)&w->image_first));
    w->temporary_bytes += bytes;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    size_t *table = w->image_first + w->graphic_count;
    for (size_t k = 0; k < slots; ++k)
    {
        table[k] = SIZE_MAX;
    }
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        w->image_first[i] = i;
        if (!im->encoded || im->format == LITRYN_TEXT_SVG_DRAWING ||
            gradient_stroke(&w->graphics[i]))
        {
            continue;
        }
        size_t at = 0;
        for (size_t k = 0; k < sizeof(size_t); ++k)
        {
            at = at << 8 | im->digest[k];
        }
        for (at &= slots - 1;; at = (at + 1) & (slots - 1))
        {
            if (table[at] == SIZE_MAX)
            {
                table[at] = i;
                break;
            }
            if (image_same(&w->graphics[table[at]].image, im))
            {
                w->image_first[i] = table[at];
                break;
            }
        }
    }
    return LITRYN_OK;
}

void litryn_text_svg_pdf_image_index_release(writer *w)
{
    if (!w->image_first)
    {
        return;
    }
    size_t slots = 16;
    while (slots < w->graphic_count * 2)
    {
        slots *= 2;
    }
    const size_t bytes = (w->graphic_count + slots) * sizeof(size_t);
    litryn_deallocate(w->bytes.allocator, w->image_first, bytes, _Alignof(size_t));
    w->temporary_bytes -= bytes;
    w->image_first = NULL;
}

/* Text as a shadow's raster reads it: each face opened once, outlines drawn into segments. */
struct litryn_text_svg_outlines
{
    litryn_allocator allocator;
    const litryn_text_display_view *view; /* Borrowed: a bent rule joins the pieces after it. */
    hb_font_t **fonts;
    size_t faces;
    hb_draw_funcs_t *draw;
};

typedef struct outline_sink
{
    litryn_vector *out;
    size_t segments;
    int64_t budget;
    litryn_result status;
} outline_sink;

static void outline_put(outline_sink *k, litryn_path_verb verb, const float *v, size_t n)
{
    if (k->status != LITRYN_OK)
    {
        return;
    }
    litryn_path_segment s = {.verb = verb};
    for (size_t i = 0; i < n && k->status == LITRYN_OK; ++i)
    {
        uint32_t bits[2];
        memcpy(&bits[0], &v[2 * i], sizeof(bits[0]));
        memcpy(&bits[1], &v[2 * i + 1], sizeof(bits[1]));
        k->status = litryn_effect_glyph_coordinate(bits[0], &s.x[i]);
        k->status =
            k->status == LITRYN_OK ? litryn_effect_glyph_coordinate(bits[1], &s.y[i]) : k->status;
    }
    k->status = k->status == LITRYN_OK && ++k->segments > LITRYN_TEXT_SVG_GLYPH_SEGMENTS
                    ? LITRYN_ERROR_LIMIT
                    : k->status;
    k->status = k->status == LITRYN_OK ? litryn_vector_append(k->out, &s, 1) : k->status;
    if (k->status != LITRYN_OK)
    {
        k->budget = 0;
    }
}

static void outline_move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    const float v[] = {x, y};
    outline_put(d, LITRYN_PATH_MOVE, v, 1);
}

static void outline_line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    const float v[] = {x, y};
    outline_put(d, LITRYN_PATH_LINE, v, 1);
}

static void outline_quad(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                         float b, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    const float v[] = {x, y, a, b};
    outline_put(d, LITRYN_PATH_QUAD, v, 2);
}

static void outline_cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y,
                          float a, float b, float c, float e, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    const float v[] = {x, y, a, b, c, e};
    outline_put(d, LITRYN_PATH_CUBIC, v, 3);
}

static void outline_close(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    outline_put(d, LITRYN_PATH_CLOSE, NULL, 0);
}

static int64_t *outline_budget(hb_draw_funcs_t *f, void *d, void *u)
{
    (void)f;
    (void)u;
    return &((outline_sink *)d)->budget;
}

void litryn_text_svg_outlines_close(litryn_text_svg_outlines *o)
{
    if (!o)
    {
        return;
    }
    hb_draw_funcs_destroy(o->draw);
    for (size_t i = 0; o->fonts && i < o->faces; ++i)
    {
        hb_font_destroy(o->fonts[i]);
    }
    if (o->fonts)
    {
        litryn_deallocate(o->allocator, o->fonts, o->faces * sizeof(*o->fonts),
                          _Alignof(hb_font_t *));
    }
    litryn_deallocate(o->allocator, o, sizeof(*o), _Alignof(litryn_text_svg_outlines));
}

litryn_result litryn_text_svg_outlines_open(litryn_allocator a, const litryn_text_display_view *v,
                                            litryn_text_svg_outlines **out)
{
    if (!v || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_svg_outlines *o = NULL;
    TRY(litryn_allocate(a, sizeof(*o), _Alignof(litryn_text_svg_outlines), (void **)&o));
    *o = (litryn_text_svg_outlines){.allocator = a, .view = v};
    const size_t faces = v->resources ? litryn_font_resources_count(v->resources) : 0;
    litryn_result s = LITRYN_OK;
    if (faces)
    {
        s = faces > SIZE_MAX / sizeof(*o->fonts)
                ? LITRYN_ERROR_LIMIT
                : litryn_allocate(a, faces * sizeof(*o->fonts), _Alignof(hb_font_t *),
                                  (void **)&o->fonts);
        if (s == LITRYN_OK)
        {
            memset(o->fonts, 0, faces * sizeof(*o->fonts));
            o->faces = faces;
        }
    }
    for (size_t i = 0; s == LITRYN_OK && i < faces; ++i)
    {
        litryn_font_resource resource;
        s = litryn_font_resources_get(v->resources, v->resource_namespace, i + 1, &resource);
        s = s == LITRYN_OK ? litryn_font_opentype_open(&resource, &o->fonts[i]) : s;
    }
    if (s == LITRYN_OK)
    {
        o->draw = hb_draw_funcs_create();
        if (!o->draw || hb_draw_funcs_is_immutable(o->draw))
        {
            s = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        else
        {
            hb_draw_funcs_set_move_to_func(o->draw, outline_move, NULL, NULL);
            hb_draw_funcs_set_line_to_func(o->draw, outline_line, NULL, NULL);
            hb_draw_funcs_set_quadratic_to_func(o->draw, outline_quad, NULL, NULL);
            hb_draw_funcs_set_cubic_to_func(o->draw, outline_cubic, NULL, NULL);
            hb_draw_funcs_set_close_path_func(o->draw, outline_close, NULL, NULL);
            hb_draw_funcs_set_get_budget_remaining_func(o->draw, outline_budget, NULL, NULL);
            hb_draw_funcs_make_immutable(o->draw);
        }
    }
    if (s != LITRYN_OK)
    {
        litryn_text_svg_outlines_close(o);
        return s;
    }
    *out = o;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_glyph_outline(litryn_text_svg_outlines *o, litryn_u64 face,
                                            litryn_u32 glyph, litryn_vector *out)
{
    if (!o || !out || !litryn_font_face_id(face) || litryn_font_face_id(face) > o->faces)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t before = out->length;
    outline_sink sink = {.out = out, .budget = INT64_C(1) << 24, .status = LITRYN_OK};
    litryn_result drawn = LITRYN_OK;
    const bool ok = draw_face_glyph(o->fonts, face, glyph, o->draw, &sink, &drawn);
    litryn_result s = drawn != LITRYN_OK ? drawn : sink.status;
    s = s == LITRYN_OK && sink.budget < 0 ? LITRYN_ERROR_LIMIT : s;
    /* As the writers: a provider's false is never an empty glyph, and no outline is one only when
     * the font says so. */
    s = s == LITRYN_OK && !ok ? LITRYN_ERROR_INVALID_ARGUMENT : s;
    if (s == LITRYN_OK && sink.segments == 0)
    {
        bool empty = false;
        s = litryn_font_opentype_empty(o->fonts[litryn_font_face_id(face) - 1], glyph, &empty);
        s = s == LITRYN_OK && !empty ? LITRYN_ERROR_INVALID_ARGUMENT : s;
    }
    if (s != LITRYN_OK)
    {
        out->length = before;
    }
    return s;
}

litryn_result litryn_text_svg_rule_outline(litryn_text_svg_outlines *o, size_t index,
                                           litryn_vector *out)
{
    if (!o || !out || !o->view || index >= o->view->rule_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_rule rule = litryn_text_display_rule_at(o->view, index), *r = &rule;
    if (!litryn_font_face_id(r->face.value) || litryn_font_face_id(r->face.value) > o->faces)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector points, kept;
    TRY(litryn_vector_init(&points, o->allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_layout_unit box[4];
    bool square = true, cut = false;
    litryn_result s = litryn_vector_init(&kept, o->allocator, sizeof(litryn_layout_unit),
                                         _Alignof(litryn_layout_unit));
    s = s == LITRYN_OK ? rule_keep(o->view, index, o->fonts, &kept, &cut) : s;
    s = s == LITRYN_OK && !cut ? face_rule_outline(o->view, index, o->fonts, &points, box, &square)
                               : s;
    const size_t before = out->length;
    /* Where it skips ink, a box for each part it keeps, as the writers fill them. */
    for (size_t j = 0; s == LITRYN_OK && cut && j < kept.length / 2; ++j)
    {
        const litryn_layout_unit *part = (const litryn_layout_unit *)kept.data + 2 * j;
        litryn_path_segment rect[5];
        s = piece_box(r, part[0], part[1], o->fonts, box);
        s = s == LITRYN_OK ? litryn_path_rectangle_segments(box[0], box[1], box[2], box[3], rect)
                           : s;
        s = s == LITRYN_OK ? litryn_vector_append(out, rect, 5) : s;
    }
    litryn_vector_destroy(&kept);
    if (s == LITRYN_OK && !cut && square && points.length)
    {
        litryn_path_segment rect[5];
        s = litryn_path_rectangle_segments(box[0], box[1], box[2], box[3], rect);
        s = s == LITRYN_OK ? litryn_vector_append(out, rect, 5) : s;
    }
    const int64_t *q = points.data;
    for (size_t i = 0; s == LITRYN_OK && !cut && !square && points.length && i <= points.length / 2;
         ++i)
    {
        const litryn_path_segment seg =
            i == points.length / 2
                ? (litryn_path_segment){.verb = LITRYN_PATH_CLOSE}
                : (litryn_path_segment){.verb = i ? LITRYN_PATH_LINE : LITRYN_PATH_MOVE,
                                        .x = {q[2 * i]},
                                        .y = {q[2 * i + 1]}};
        s = litryn_vector_append(out, &seg, 1);
    }
    if (s != LITRYN_OK)
    {
        out->length = before;
    }
    litryn_vector_destroy(&points);
    return s;
}

litryn_result litryn_text_svg_rule_segments(litryn_text_svg_outlines *o, size_t index,
                                            size_t *count)
{
    if (!o || !count || !o->view || index >= o->view->rule_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_rule r = litryn_text_display_rule_at(o->view, index);
    if (!r.bent && !rule_skips(&r))
    {
        *count = 5;
        return LITRYN_OK;
    }
    litryn_vector segments;
    TRY(litryn_vector_init(&segments, o->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    const litryn_result s = litryn_text_svg_rule_outline(o, index, &segments);
    *count = segments.length;
    litryn_vector_destroy(&segments);
    return s;
}
