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
#include <stdlib.h>
#include <string.h>

litryn_result litryn_text_svg_append(writer *w, const char *s, size_t n)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    if (w->work.appends != SIZE_MAX)
    {
        ++w->work.appends;
    }
    /* A generated PDF stream being staged (body, deflated) is bounded by storage alone: output
     * is judged on what is written into it. */
    const size_t cap = w->staging ? SIZE_MAX : w->limits.output_bytes;
    if (w->handed > cap || n > cap - w->handed - w->bytes.length)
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

/* A face value as what is written has it. The paint of an editor's page outlasts the fonts it was
 * painted with (PUBLISHING "Pending pages"), so it calls a face by its number in all of them. */
static litryn_u64 face_written(const writer *w, litryn_u64 value)
{
    return w->numbered ? litryn_font_resources_numbered(w->numbered, value) : value;
}

/* Past a million units, more than three times the widest page, a number is the million: what
 * stands there is off every page.
 * Both intermediate magnitudes are < 2^50, so binary64 round-to-nearest
 * contributes at most 1/16 each in scaled units. Truncation after adding 1/2
 * contributes at most 1/2: total <= 5/8 nanounit, not exact decimal rounding.
 * This downstream approximation never feeds a native layout decision. */
litryn_result litryn_text_svg_format_number(double n, litryn_text_svg_decimal *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!isfinite(n))
    {
        return LITRYN_ERROR_LIMIT;
    }
    bool negative = n < 0;
    double magnitude = fmin(fabs(n), 1000000);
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
    const double cx = (left + right) / 2;
    const double cy = (top + bottom) / 2;
    const double width = right - left;
    const double height = bottom - top;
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
    const double dx = cos(turn);
    const double dy = -sin(turn);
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
        const double dx = (double)(stroke->right - stroke->left);
        const double dy = (double)(stroke->bottom - stroke->top);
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
    /* With image_refer a file's picture is defined once, by its digest, and placed by <use>. */
    const bool refer = w->image_refer && litryn_text_svg_image_defined(im);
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

/* The name of a page's clip, mask or gradient, by the page's number: what is known of a page whose
 * paint defines one says that number too (graphic_defines). */
static litryn_result ordinal_id(writer *w, const char *prefix, size_t page, size_t ordinal)
{
    TRY(literal(w, prefix));
    const size_t number = w->paging ? w->paging->numbers[page] : page;
    TRY(integer(w, w->paging && w->paging->isolated ? 0 : number));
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
        const double x = r[k & 1 ? 2 : 0] - m[4];
        const double y = r[k & 2 ? 3 : 1] - m[5];
        const double u = (m[3] * x - m[2] * y) / det;
        const double v = (m[0] * y - m[1] * x) / det;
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
    size_t next = 0;
    size_t page = SIZE_MAX;
    size_t ordinal = 0;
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
    if (scope->object && scope->made)
    {
        TRY(literal(w, " data-made=\"\""));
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
    size_t end = first;
    size_t masks = 0;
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

litryn_result litryn_text_svg_spot_place(const litryn_text_svg_inks *inks, const litryn_ink *ink,
                                         size_t *out)
{
    *out = inks ? litryn_spot_find(inks->spots, inks->spot_count, ink->spot) : SIZE_MAX;
    return *out == SIZE_MAX ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
}

/* What an ink is, for a reader of the SVG and HTML, which show its preview, after an attribute's
 * opening: `cmyk c m y k"` (with ` black` for the built-in), `gray share`, `lab L a b`, `spot place
 * tint` or `registration tint`. None is written for sRGB, nor in the editor's glyph-run form, whose
 * reader admits none. */
static litryn_result svg_ink_in(writer *w, const char *attribute, const litryn_ink *ink)
{
    if (w->limits.glyph_runs || !ink->space)
    {
        return LITRYN_OK;
    }
    static const char *const spaces[] = {"", "gray ", "cmyk ", "lab ", "spot ", "registration "};
    TRY(literal(w, attribute));
    TRY(literal(w, ink->space < 6 ? spaces[ink->space] : ""));
    if (ink->space == LITRYN_INK_SPOT)
    {
        size_t place = 0;
        TRY(litryn_text_svg_spot_place(w->inks, ink, &place));
        TRY(integer(w, place));
        TRY(literal(w, " "));
    }
    /* Grey as its share, which is what source writes; the rest as the PDF's components. */
    TRY(ink->space == LITRYN_INK_GRAY ? ink_decimal(w, ink->value[0], LITRYN_INK_ONE)
                                      : ink_values(w, ink, true));
    return literal(w, ink->flags & LITRYN_INK_BLACK ? " black\"" : "\"");
}

/* An element's ink, ` data-ink="…"`, and ` data-overprint="1"` where it overprints. */
static litryn_result svg_ink(writer *w, const litryn_ink *ink, bool overprint)
{
    TRY(svg_ink_in(w, " data-ink=\"", ink));
    return literal(w, overprint && !w->limits.glyph_runs ? " data-overprint=\"1\"" : "");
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
            w->file->lab = true;
            TRY(literal(w, stroke ? "/lab CS " : "/lab cs "));
            break;
        case LITRYN_INK_SPOT:
        {
            size_t place = 0;
            TRY(litryn_text_svg_spot_place(w->inks, ink, &place));
            TRY(literal(w, "/sp"));
            TRY(integer(w, place));
            TRY(literal(w, stroke ? " CS " : " cs "));
            break;
        }
        case LITRYN_INK_REGISTRATION:
            w->file->registration = true;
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

litryn_result litryn_text_svg_pdf_pen(writer *w, const litryn_text_pen *pen)
{
    TRY(litryn_text_svg_pdf_color(w, pen->color, &pen->ink, true));
    TRY(number(w, (double)pen->width / 4294967296.0));
    TRY(literal(w, " w "));
    TRY(integer(w, pen->join));
    return literal(w, " j 4 M\n");
}

/* A colour of a paint attribute, `#rrggbb"`, which ends it. */
static litryn_result svg_color(writer *w, litryn_u32 color)
{
    static const char digits[] = "0123456789abcdef";
    char value[8] = {'#', 0, 0, 0, 0, 0, 0, '"'};
    for (size_t i = 0; i < 6; ++i)
    {
        value[1 + i] = digits[(color >> (20 - 4 * i)) & 15u];
    }
    return litryn_text_svg_append(w, value, sizeof(value));
}

/* An authored text color; absent, the root's black shows through. */
static litryn_result svg_fill(writer *w, litryn_u32 color)
{
    if (!color)
    {
        return LITRYN_OK;
    }
    TRY(literal(w, " fill=\""));
    return svg_color(w, color);
}

/* What an SVG path is stroked with: the pen's colour, width and join (4 is SVG's own miter
 * limit). */
static litryn_result svg_pen(writer *w, const litryn_text_pen *pen)
{
    static const char *const joins[] = {"", " stroke-linejoin=\"round\"",
                                        " stroke-linejoin=\"bevel\""};
    TRY(literal(w, " stroke=\""));
    TRY(svg_color(w, pen->color));
    TRY(literal(w, " stroke-width=\""));
    TRY(number(w, (double)pen->width / 4294967296.0));
    TRY(literal(w, "\""));
    return literal(w, pen->join < 3 ? joins[pen->join] : "");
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
        if (!memcmp(t->box, box, sizeof(t->box)) && t->gradient &&
            (t->gradient == index ||
             litryn_gradient_equal(&v->gradients[t->gradient - 1], gradient)))
        {
            *out = k;
            return LITRYN_OK;
        }
    }
    litryn_gradient kept = *gradient;
    if (w->file) /* One that an earlier page of the PDF painted with, its stops kept there. */
    {
        TRY(litryn_stop_table_translate_gradient(&w->file->stops, v->stops, gradient->stops,
                                                 &kept.stops));
        for (size_t k = 0; k < w->text_shade_count; ++k)
        {
            text_shade *t = &w->text_shades[k];
            if (!t->gradient && !memcmp(t->box, box, sizeof(t->box)) &&
                litryn_gradient_equal(&t->kept, &kept))
            {
                t->gradient = index;
                *out = k;
                return LITRYN_OK;
            }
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
                      .kept = kept,
                      .page = SIZE_MAX,
                      .run = SIZE_MAX};
    memcpy(t->box, box, sizeof(t->box));
    litryn_text_svg_gradient *gr = &t->g.gradient;
    /* Its stops, the view's, as long as what is painted is. */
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
    TRY(literal(w, "<path data-text-stroke=\"\" d=\""));
    TRY(litryn_text_svg_glyph_stroke_path(w, fonts, draw, d, transform));
    TRY(literal(w, "\" fill=\"none\""));
    TRY(svg_pen(w, &st->pen));
    TRY(svg_ink(w, &st->pen.ink, overprint));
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
                                     r->inline_start};
    const litryn_layout_unit y[4] = {top, top, bottom, bottom};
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
    double d[3];
    double ends[5] = {0};
    for (size_t i = 1; i <= degree; ++i)
    {
        d[i - 1] = (double)i * a[i];
    }
    const size_t turns = band_poly_roots(d, degree - 1, ends + 1);
    ends[turns + 1] = 1;
    size_t n = 0;
    for (size_t k = 0; k <= turns; ++k)
    {
        double lo = ends[k];
        double hi = ends[k + 1];
        const double flo = band_poly(a, degree, lo);
        const double fhi = band_poly(a, degree, hi);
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
    /* A root bisected to the last bit may stand a rounding outside the band it bounds. */
    const double slack = (high - low) * 1e-9;
    /* A piece keeps within its control points: most of a glyph's are nowhere near its underline. */
    bool above = true;
    bool below = true;
    for (size_t j = 0; j <= degree; ++j)
    {
        above = above && p[j][1] > high + 2 * slack;
        below = below && p[j][1] < low - 2 * slack;
    }
    if (above || below)
    {
        return;
    }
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
    n += degree ? band_poly_roots(du, degree - 1, at + n) : 0;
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

static void band_segment(ink_crossing *c, const double (*p)[2], size_t degree)
{
    double q[4][2];
    for (size_t i = 0; i <= degree; ++i)
    {
        q[i][0] = c->map[0] * p[i][0] + c->map[2] * p[i][1];
        q[i][1] = c->map[1] * p[i][0] + c->map[3] * p[i][1];
    }
    litryn_text_svg_band_reach((const double (*)[2])q, degree, c->low, c->high, &c->least,
                               &c->most);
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

void litryn_text_svg_crossings_release(ink_crossings *known, litryn_allocator a)
{
    litryn_deallocate(a, known->entries, known->slots * sizeof(ink_crossing),
                      _Alignof(ink_crossing));
    hb_draw_funcs_destroy(known->draw);
    litryn_vector_destroy(&known->gaps);
    *known = (ink_crossings){0};
}

static bool same_values(const double *a, const double *b, size_t count)
{
    while (count && a[count - 1] == b[count - 1])
    {
        --count;
    }
    return !count;
}

/* Where the table holds the crossing `c`, or would. */
static ink_crossing *crossing_at(const ink_crossings *known, const ink_crossing *c)
{
    const double told[] = {c->map[0], c->map[1], c->map[2], c->map[3], c->low, c->high};
    litryn_u64 key = c->face * UINT64_C(11400714819323198485) ^ c->glyph;
    for (size_t i = 0; i < 6; ++i)
    {
        litryn_u64 bits;
        memcpy(&bits, &told[i], sizeof(bits));
        key = (key ^ (key >> 32) ^ bits) * UINT64_C(11400714819323198485);
    }
    for (size_t at = litryn_hash_slot(key, known->slots - 1);; at = (at + 1) & (known->slots - 1))
    {
        ink_crossing *const e = &known->entries[at];
        if (!e->face || (e->face == c->face && e->glyph == c->glyph && e->low == c->low &&
                         e->high == c->high && same_values(e->map, c->map, 4)))
        {
            return e;
        }
    }
}

/* Room for one crossing more, at most half of the table's slots used, and what reads outlines. */
static litryn_result crossing_room(ink_crossings *known, litryn_allocator a)
{
    if (!known->draw)
    {
        hb_draw_funcs_t *draw = hb_draw_funcs_create();
        if (!draw || hb_draw_funcs_is_immutable(draw))
        {
            hb_draw_funcs_destroy(draw);
            return LITRYN_ERROR_OUT_OF_MEMORY;
        }
        hb_draw_funcs_set_line_to_func(draw, band_line, NULL, NULL);
        hb_draw_funcs_set_quadratic_to_func(draw, band_quad, NULL, NULL);
        hb_draw_funcs_set_cubic_to_func(draw, band_cubic, NULL, NULL);
        hb_draw_funcs_make_immutable(draw);
        known->draw = draw;
    }
    if (known->count < known->slots / 2)
    {
        return LITRYN_OK;
    }
    const ink_crossings was = *known;
    ink_crossings grown = was;
    grown.slots = was.slots ? 2 * was.slots : 256;
    const size_t bytes = (grown.slots - was.slots) * sizeof(ink_crossing);
    if (bytes > was.room)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(a, grown.slots * sizeof(ink_crossing), _Alignof(ink_crossing),
                        (void **)&grown.entries));
    memset(grown.entries, 0, grown.slots * sizeof(ink_crossing));
    for (size_t i = 0; i < was.slots; ++i)
    {
        if (was.entries[i].face)
        {
            *crossing_at(&grown, &was.entries[i]) = was.entries[i];
        }
    }
    litryn_deallocate(a, was.entries, was.slots * sizeof(ink_crossing), _Alignof(ink_crossing));
    grown.room = was.room - bytes;
    *known = grown;
    return LITRYN_OK;
}

/* What `asked` meets, its outline read the first time it is asked for. */
static litryn_result crossing_find(ink_crossings *known, litryn_allocator a,
                                   hb_font_t *const *fonts, const ink_crossing *asked,
                                   const ink_crossing **out)
{
    TRY(crossing_room(known, a));
    ink_crossing *const e = crossing_at(known, asked);
    if (!e->face)
    {
        ink_crossing read = *asked;
        read.least = INFINITY;
        read.most = -INFINITY;
        litryn_result drawn = LITRYN_OK;
        (void)draw_face_glyph(fonts, read.face, read.glyph, known->draw, &read, &drawn);
        TRY(drawn);
        *e = read;
        ++known->count;
    }
    *out = e;
    return LITRYN_OK;
}

/* Whether a rule skips ink (LANGUAGE §5): an underline or overline not written `skip: false`
 * nor over a CJK run (LITRYN_TEXT_RULE_WHOLE), on a line that is not bent onto a path. */
static bool rule_skips(const litryn_text_rule *r)
{
    return r->kind != LITRYN_TEXT_RULE_STRIKE && !(r->line_set & LITRYN_TEXT_RULE_WHOLE) &&
           !r->bent;
}

/* What of line r->line the ink of its glyphs, a text-stroke's round them too, takes from the band
 * [top, bottom) its rule `r` inks, which skips ink: into known->gaps, where the last rule's stand
 * if they are these. The band is in line space, a turned cell's glyphs mapped back through its
 * turn, so every writer and the effect raster cut it alike. */
static litryn_result line_gaps(const litryn_text_display_view *v, const litryn_text_rule *r,
                               hb_font_t *const *fonts, litryn_layout_unit top,
                               litryn_layout_unit bottom, litryn_allocator a, ink_crossings *known)
{
    const double one = 4294967296.0;
    const double th = (double)(bottom - top) / one;
    /* A turned cell's page point back into its line: anchor + axes^-1 (point - place). */
    double inverse[6] = {1, 0, 0, 1, 0, 0};
    if (r->axes[0] || r->axes[1])
    {
        const double ax = (double)r->axes[0] / one;
        const double ay = (double)r->axes[1] / one;
        const double bx = (double)r->axes[2] / one;
        const double by = (double)r->axes[3] / one;
        const double det = ax * by - bx * ay;
        if (!(det != 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const double px = (double)r->place[0] / one;
        const double py = (double)r->place[1] / one;
        inverse[0] = by / det;
        inverse[1] = -ay / det;
        inverse[2] = -bx / det;
        inverse[3] = ax / det;
        inverse[4] = (double)r->anchor[0] / one - (inverse[0] * px + inverse[2] * py);
        inverse[5] = (double)r->anchor[1] / one - (inverse[1] * px + inverse[3] * py);
    }
    if (known->read && known->line == r->line && known->band[0] == top &&
        known->band[1] == bottom && same_values(known->inverse, inverse, 6))
    {
        return LITRYN_OK;
    }
    known->read = false;
    known->gaps.length = 0;
    if (!known->gaps.element_size)
    {
        TRY(litryn_vector_init(&known->gaps, a, 2 * sizeof(double), _Alignof(double)));
    }
    const litryn_text_display_page_records *page = litryn_text_display_records_at(v, r->page);
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, r->page);
    size_t first;
    const size_t count = litryn_text_display_line_draws(page, r->line - page->line, &first);
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_text_draw d =
            litryn_text_display_read_draw(&records, page->first_draw + first + k);
        const litryn_text_draw_style *style = litryn_text_display_read_style(&records, &d);
        /* Stroked, its ink reaches half the pen past its outline. */
        const double pen = (double)style->pen.width / one / 2;
        double g[6];
        TRY(litryn_text_svg_transform(&d, style, g));
        double m[6];
        for (size_t c = 0; c < 3; ++c)
        {
            const double x = g[2 * c];
            const double y = g[2 * c + 1];
            m[2 * c] = inverse[0] * x + inverse[2] * y + (c == 2 ? inverse[4] : 0);
            m[2 * c + 1] = inverse[1] * x + inverse[3] * y + (c == 2 ? inverse[5] : 0);
        }
        ink_crossing asked = {.face = litryn_font_face_outlines(d.geometry.face.value),
                              .glyph = d.geometry.glyph,
                              .map = {m[0], m[1], m[2], m[3]},
                              .low = (double)top / one - m[5] - pen,
                              .high = (double)bottom / one - m[5] + pen};
        /* A glyph upright in its line meets the band at the same places of its design however wide
         * it is set, which a line's glyph scaling changes from line to line. */
        double unit = 1;
        if (m[1] == 0 && m[0] > 0)
        {
            unit = m[0];
            asked.map[0] = 1;
            asked.map[2] /= unit;
        }
        const ink_crossing *met = NULL;
        TRY(crossing_find(known, a, fonts, &asked, &met));
        if (!(met->least <= met->most))
        {
            continue; /* No ink in the band. */
        }
        const double gap[2] = {m[4] + unit * met->least - pen - th,
                               m[4] + unit * met->most + pen + th};
        TRY(litryn_vector_append(&known->gaps, gap, 1));
        double (*gaps)[2] = known->gaps.data;
        size_t at = known->gaps.length - 1;
        for (; at && gaps[at - 1][0] > gap[0]; --at)
        {
            memcpy(gaps[at], gaps[at - 1], sizeof(gap));
        }
        memcpy(gaps[at], gap, sizeof(gap));
    }
    known->line = r->line;
    known->band[0] = top;
    known->band[1] = bottom;
    memcpy(known->inverse, inverse, sizeof(inverse));
    known->read = true;
    return LITRYN_OK;
}

/* Where the line that rule i is part of ends after the rule, or starts before it; `to` where it
 * reaches that far: its text's colour, face or size may change on the way, which makes each part a
 * rule of its own. */
static double rule_reach(const litryn_text_display_view *v, size_t i, bool after, double to)
{
    const double one = 4294967296.0;
    litryn_text_rule r = litryn_text_display_rule_at(v, i);
    for (;;)
    {
        const double end = (double)(after ? r.inline_end : r.inline_start) / one;
        if (after ? end >= to : end <= to)
        {
            return to;
        }
        if (after ? i + 1 >= v->rule_count : !i)
        {
            return end;
        }
        i = after ? i + 1 : i - 1;
        const litryn_text_rule next = litryn_text_display_rule_at(v, i);
        if (next.page != r.page || next.line != r.line || next.kind != r.kind ||
            !rule_skips(&next) ||
            (after ? next.inline_start != r.inline_end : next.inline_end != r.inline_start))
        {
            return end;
        }
        r = next;
    }
}

/* Whether the part of rule i's line from the gap that ends at `clear` to the one that starts at
 * `low`, infinite where there is none, which the rule has some of, is shorter than `least`: a gap
 * cuts it, at one side or both, and its line's own start or end may be the other. */
static bool rule_dot(const litryn_text_display_view *v, size_t i, double clear, double low,
                     double least)
{
    const double start = (double)litryn_text_display_rule_at(v, i).inline_start / 4294967296.0;
    const double enough = (clear > start ? clear : start) + least;
    const double to = rule_reach(v, i, true, low < enough ? low : enough);
    if (to >= enough)
    {
        return false;
    }
    const double before = to - least;
    const double from = rule_reach(v, i, false, clear > before ? clear : before);
    return from > before && (from == clear || to == low);
}

/* The parts of rule i an underline or overline keeps where it skips ink (rule_skips), as an SVG
 * decoration's are cut (app/native_scene_drawing.c svg_band_keep): across each glyph of its line
 * from the least to the greatest u where the glyph's ink meets the band the rule inks, widened by
 * the band's thickness on either side; a part its text's pen strokes ends half the pen before the
 * gap, where its own ink then ends. Nothing a gap leaves is shorter than 0.15 em, its pen
 * included (rule_dot): it would read as a full stop. Into `spans` (pairs of layout units, ascending
 * and apart, within the rule) the parts kept; *cut false, and `spans` empty, where no glyph meets
 * the band. */
static litryn_result rule_keep(const litryn_text_display_view *v, size_t i, hb_font_t *const *fonts,
                               ink_crossings *known, litryn_vector *spans, bool *cut)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i);
    const litryn_text_rule *r = &rule;
    *cut = false;
    spans->length = 0;
    if (!rule_skips(r))
    {
        return LITRYN_OK;
    }
    litryn_layout_unit top;
    litryn_layout_unit bottom;
    {
        hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1];
        hb_font_t *font = NULL;
        TRY(litryn_font_opentype_instance(base, r->face.value, &font));
        const litryn_result made = rule_stroke(r, font, &top, &bottom);
        litryn_font_opentype_release(base, font);
        TRY(made);
    }
    const litryn_layout_unit edge = r->pen.width - r->pen.width / 2;
    if (top < INT64_MIN + edge || bottom > INT64_MAX - edge)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(line_gaps(v, r, fonts, top - edge, bottom + edge, spans->allocator, known));
    const double one = 4294967296.0;
    const double reach = (double)edge / one;
    const double from = (double)r->inline_start / one;
    const double to = (double)r->inline_end / one;
    const double least = 0.15 * (double)r->materialized_size / one - (double)r->pen.width / one;
    const double (*gaps)[2] = known->gaps.data;
    double clear = -INFINITY; /* Where the gaps before end. */
    for (size_t k = 0; k <= known->gaps.length; ++k)
    {
        const bool last = k == known->gaps.length;
        const double low = last ? INFINITY : gaps[k][0] - reach;
        const double high = last ? INFINITY : gaps[k][1] + reach;
        const litryn_layout_unit piece[2] = {
            clear <= from ? r->inline_start : (litryn_layout_unit)ceil(clear * one),
            low >= to ? r->inline_end : (litryn_layout_unit)floor(low * one)};
        const bool some = low > clear && clear < to && low > from;
        const bool dot = some && rule_dot(v, i, clear, low, least);
        if (some && piece[0] < piece[1] && !dot)
        {
            TRY(litryn_vector_append(spans, piece, 2));
        }
        *cut |= dot || (!last && high > from && low < to);
        clear = high > clear ? high : clear;
    }
    if (!*cut)
    {
        spans->length = 0;
    }
    return LITRYN_OK;
}

/* Whether rule i of a view continues the outline of rule i - 1 (litryn_text_rule_joins). */
static bool rule_continues(const litryn_text_display_view *v, size_t i)
{
    if (!i || i >= v->rule_count)
    {
        return false;
    }
    const litryn_text_rule a = litryn_text_display_rule_at(v, i - 1);
    const litryn_text_rule b = litryn_text_display_rule_at(v, i);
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
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i);
    const litryn_text_rule *r = &rule;
    const int64_t one = INT64_C(1) << 32;
    const int64_t a = r->axes[0];
    const int64_t b = r->axes[1];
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
    litryn_layout_unit corner[8];
    litryn_layout_unit next[8];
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
    const litryn_text_rule rule = litryn_text_display_rule_at(v, i);
    const litryn_text_rule *r = &rule;
    hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1];
    hb_font_t *font = NULL;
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
    hb_font_t *base = fonts[litryn_font_face_id(r->face.value) - 1];
    hb_font_t *font = NULL;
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

/* rule_keep for a writer, whose storage the crossings found are part of. */
static litryn_result rule_kept(writer *w, const litryn_text_display_view *v, size_t i,
                               hb_font_t *const *fonts, litryn_vector *spans, bool *cut)
{
    ink_crossings *const known = &w->crossings;
    const size_t slots = known->slots;
    known->room = w->limits.storage_bytes > w->temporary_bytes
                      ? w->limits.storage_bytes - w->temporary_bytes
                      : 0;
    const litryn_result made = rule_keep(v, i, fonts, known, spans, cut);
    w->temporary_bytes += (known->slots - slots) * sizeof(ink_crossing);
    w->work.peak_bytes =
        w->temporary_bytes > w->work.peak_bytes ? w->temporary_bytes : w->work.peak_bytes;
    w->work.crossings = known->count;
    return made;
}

/* A rule's element up to its outline's end: its tuple (its line `line` of its page, its face and
 * bounds) and its box's corners, or a bent rule's outline (`points`, (x, y) pairs) in page
 * inches. */
static litryn_result svg_rule_path(writer *w, const litryn_text_rule *r, size_t line,
                                   const litryn_layout_unit values[4],
                                   const litryn_text_svg_decimal c[4], const litryn_vector *points)
{
    TRY(literal(w, "<path data-rule=\"1 "));
    TRY(integer(w, line));
    TRY(literal(w, " "));
    TRY(integer(w, face_written(w, r->face.value)));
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
            litryn_text_svg_decimal x;
            litryn_text_svg_decimal y;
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
    const litryn_text_rule rule = litryn_text_display_rule_at(v, index);
    const litryn_text_rule *r = &rule;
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
    const size_t line = r->line - litryn_text_display_page_at(v, p).first_line;
    litryn_layout_unit values[4];
    bool square = true, cut = false;
    litryn_vector points;
    litryn_vector kept;
    TRY(litryn_vector_init(&points, w->bytes.allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_result made = litryn_vector_init(&kept, w->bytes.allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit));
    made = made == LITRYN_OK ? rule_kept(w, v, index, fonts, &kept, &cut) : made;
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
        made = made == LITRYN_OK ? svg_rule_path(w, r, line, values, c, square ? NULL : &points)
                                 : made;
        made = made == LITRYN_OK ? literal(w, " Z\" pointer-events=\"none\"") : made;
        if (made == LITRYN_OK && t)
        {
            made = literal(w, " fill=\"url(#");
            made = made == LITRYN_OK ? ordinal_id(w, "litryn-gradient-", p, t->ordinal) : made;
            made = made == LITRYN_OK ? literal(w, ")\"") : made;
        }
        else if (made == LITRYN_OK)
        {
            made = svg_fill(w, r->color);
            made = made == LITRYN_OK ? svg_ink(w, &r->ink, false) : made;
        }
        if (made == LITRYN_OK && r->pen.width)
        {
            made = svg_pen(w, &r->pen);
            made = made == LITRYN_OK ? svg_ink_in(w, " data-stroke-ink=\"", &r->pen.ink) : made;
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
 * which `sh` paints as gradient text's does, and stroked where it has its text's pen. */
static litryn_result pdf_rule(writer *w, const litryn_text_display_view *v, size_t index,
                              hb_font_t **fonts)
{
    const litryn_text_rule rule = litryn_text_display_rule_at(v, index);
    const litryn_text_rule *r = &rule;
    if (rule_continues(v, index))
    {
        return LITRYN_OK; /* Its outline is its first piece's. */
    }
    litryn_layout_unit at[4];
    bool square = true, cut = false;
    litryn_vector points;
    litryn_vector kept;
    TRY(litryn_vector_init(&points, w->bytes.allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_result made = litryn_vector_init(&kept, w->bytes.allocator, sizeof(litryn_layout_unit),
                                            _Alignof(litryn_layout_unit));
    made = made == LITRYN_OK ? rule_kept(w, v, index, fonts, &kept, &cut) : made;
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

/* A rule's path in PDF: its box, or a bent rule's outline (`points`). */
static litryn_result pdf_rule_shape(writer *w, const litryn_layout_unit at[4],
                                    const litryn_vector *points)
{
    if (!points)
    {
        const double box[] = {(double)at[0] / 4294967296.0, (double)at[1] / 4294967296.0,
                              (double)(at[2] - at[0]) / 4294967296.0,
                              (double)(at[3] - at[1]) / 4294967296.0};
        TRY(litryn_text_svg_pdf_numbers(w, box, 4));
        return literal(w, "re");
    }
    const int64_t *p = points->data;
    for (size_t i = 0; i < points->length / 2; ++i)
    {
        const double point[] = {(double)p[2 * i] / 4294967296.0,
                                (double)p[2 * i + 1] / 4294967296.0};
        TRY(litryn_text_svg_pdf_numbers(w, point, 2));
        TRY(literal(w, i ? "l " : "m "));
    }
    return literal(w, "h");
}

/* pdf_rule's marks: its paint, its pen and its path, filled and stroked. */
static litryn_result pdf_rule_path(writer *w, const litryn_text_display_view *v,
                                   const litryn_text_rule *r, const litryn_layout_unit at[4],
                                   const litryn_vector *points)
{
    if (r->gradient)
    {
        size_t k = 0;
        TRY(litryn_text_svg_text_shade_find(w, v, r->gradient, r->line, &k));
        TRY(literal(w, "q "));
        TRY(pdf_rule_shape(w, at, points));
        TRY(literal(w, " W n /tg"));
        TRY(integer(w, k));
        TRY(literal(w, " sh Q\n"));
        if (!r->pen.width)
        {
            return LITRYN_OK;
        }
    }
    TRY(literal(w, "q\n"));
    if (!r->gradient)
    {
        TRY(pdf_fill(w, r->color, &r->ink));
    }
    if (r->pen.width)
    {
        TRY(litryn_text_svg_pdf_pen(w, &r->pen));
    }
    TRY(pdf_rule_shape(w, at, points));
    return literal(w, r->gradient ? " S\nQ\n" : r->pen.width ? " B\nQ\n" : " f\nQ\n");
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
    const litryn_result r = rule_kept(w, v, i, fonts, &kept, &cut);
    *count = cut ? kept.length / 2 : 1;
    litryn_vector_destroy(&kept);
    return r;
}

/* One `paint:glyphs:rules` run per frame painting on this page, in paint order. Lines are
 * ordered by their frame's paint, so a run is contiguous and these counts assign each painted
 * glyph and rule element (rule_elements) to its frame exactly, with no geometry. Only the editor's
 * page section has it: it is workspace data and no proof or page key depends on it. */
static litryn_result frame_runs(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                const litryn_glyph_geometry_page *page, size_t p, size_t rule)
{
    TRY(litryn_text_svg_page_heads(w, v, p));
    size_t head = 0;
    size_t glyphs = 0;
    size_t rules = 0;
    bool any = false;
    for (size_t l = page->first_line; l < page->first_line + page->line_count; ++l)
    {
        /* Only a line with draws has a head. Empty lines can still paint rules. */
        if (head < w->head_count && w->heads[head].line == l)
        {
            glyphs += w->heads[head].end - w->heads[head].first;
            ++head;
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
    if (head != w->head_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return any ? literal(w, "\"") : LITRYN_OK;
}

/* One `paint:source` pair per paint a frame's own layer adds on this page (its box's fill and
 * stroke, its column rules, its paragraph boxes), in stream order, from the page's first graphic
 * `next`: what Layers' Hide takes with the frame's text. Editor section only, as frame_runs. */
static litryn_result frame_paints(writer *w, size_t p, size_t next)
{
    bool any = false;
    size_t last_frame = 0;
    size_t last_source = SIZE_MAX;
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

/* The head of the line whose draws start at draw k of the current page
 * (litryn_text_svg_page_heads). */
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
 * end: a run is the consecutive draws of one frame's lines of one flow on a page (the whole page
 * when lines have no owner), or those of a line repeated there, which stands elsewhere in the
 * text; it is read from its lines' heads (litryn_text_svg_page_heads). Painted diagnostics are
 * relative to their run, so an unchanged page keeps identical bytes when earlier text of any story
 * moves, though it paints several stories, and their notes, and a table's header and footer rows.
 * SIZE_MAX when the heads are not the page's. */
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
    if (litryn_text_svg_page_heads(w, v, p) != LITRYN_OK)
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
    const litryn_text_svg_line *of = order ? &order[h->line] : NULL;
    const line_head *stop = w->heads + w->head_count;
    for (; h < stop; ++h)
    {
        const litryn_text_svg_line *at = order ? &order[h->line] : NULL;
        if (at != of &&
            (at->paint != of->paint || at->flow != of->flow || at->repeated || of->repeated))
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
 * equal keys still mean equal inputs, at a fraction of eight bytes per word. */
static litryn_result key_words(litryn_vector *key, const litryn_u64 *words, size_t count)
{
    const size_t start = key->length;
    if (count > (SIZE_MAX - start) / 10)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(key, start + count * 10));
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

/* An ink by its values (LANGUAGE §5): what data-ink writes, a spot ink by its id, whose place among
 * the document's is the same while these are. */
static litryn_result key_ink(litryn_vector *key, const litryn_ink *ink)
{
    KEY(ink->space, ink->flags, ink->spot, ink->value[0], ink->value[1], ink->value[2],
        ink->value[3]);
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

/* Whether graphic g defines something its page's paint then names by the page's number
 * (ordinal_id): a clip, a mask, a gradient. */
static bool graphic_defines(const litryn_text_svg_graphic *g)
{
    switch (g->op)
    {
        case LITRYN_TEXT_SVG_OPEN:
            return g->scope.clipped || g->scope.mask;
        case LITRYN_TEXT_SVG_MASK_OPEN:
            return true;
        case LITRYN_TEXT_SVG_PAINT:
            return g->gradient.count || g->align;
        case LITRYN_TEXT_SVG_CLOSE:
        case LITRYN_TEXT_SVG_MASK_CLOSE:
            break;
    }
    return false;
}

/* Every field of a record its paint in the editor's form is made of (graphic). */
litryn_result litryn_text_svg_graphics_key(const litryn_text_svg_graphic *graphics, size_t count,
                                           size_t first_line, litryn_vector *key, bool *defines)
{
    /* Graphics hold figure paints as well as model objects; only their fields matter. */
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        *defines = *defines || graphic_defines(g);
        KEY(g->op, g->source, g->before_line - first_line, g->line, (litryn_u64)g->left,
            (litryn_u64)g->top, (litryn_u64)g->right, (litryn_u64)g->bottom, (litryn_u64)g->stroke,
            g->rgb[0], g->rgb[1], g->rgb[2], g->scope.figure_story, g->scope.figure);
        KEY(g->scope.object, g->scope.free, g->scope.made);
        if (g->scope.figure || g->scope.object)
        {
            /* The id it is written by, which its text's new name changes. */
            const size_t named = strlen(g->scope.figure_story_id);
            KEY(named);
            TRY(litryn_vector_append(key, g->scope.figure_story_id, named));
        }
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
    return LITRYN_OK;
}

#undef KEY

static int glyph_order(const void *a, const void *b)
{
    const litryn_text_svg_glyph *x = a;
    const litryn_text_svg_glyph *y = b;
    return x->face != y->face ? (x->face > y->face) - (x->face < y->face)
                              : (x->glyph > y->glyph) - (x->glyph < y->glyph);
}

void litryn_text_svg_glyphs_release(writer *w)
{
    glyph_set *s = &w->glyphs;
    litryn_deallocate(w->bytes.allocator, s->entries, s->slots * sizeof(entry), _Alignof(entry));
    litryn_deallocate(w->bytes.allocator, s->list, s->slots / 2 * sizeof(*s->list),
                      _Alignof(litryn_text_svg_glyph));
    w->temporary_bytes -= s->slots * sizeof(entry) + s->slots / 2 * sizeof(*s->list);
    *s = (glyph_set){0};
}

/* Room for one glyph more, at most half of the table's slots used. */
static litryn_result glyph_room(writer *w)
{
    const glyph_set was = w->glyphs;
    if (was.count < was.slots / 2)
    {
        return LITRYN_OK;
    }
    const size_t width = sizeof(entry) + sizeof(litryn_text_svg_glyph);
    if (was.slots > SIZE_MAX / 2 / width)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    glyph_set s = {.slots = was.slots ? 2 * was.slots : 256, .count = was.count};
    const size_t bytes = s.slots * sizeof(entry) + s.slots / 2 * sizeof(*s.list);
    if (w->temporary_bytes > w->limits.storage_bytes ||
        bytes > w->limits.storage_bytes - w->temporary_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, s.slots * sizeof(entry), _Alignof(entry),
                        (void **)&s.entries));
    const litryn_result made = litryn_allocate(w->bytes.allocator, s.slots / 2 * sizeof(*s.list),
                                               _Alignof(litryn_text_svg_glyph), (void **)&s.list);
    if (made != LITRYN_OK)
    {
        litryn_deallocate(w->bytes.allocator, s.entries, s.slots * sizeof(entry), _Alignof(entry));
        return made;
    }
    memset(s.entries, 0, s.slots * sizeof(entry));
    for (size_t i = 0; i < was.slots; ++i)
    {
        const entry e = was.entries[i];
        if (e.face)
        {
            s.entries[slot(s.entries, s.slots, e.face, e.glyph)] = e;
        }
    }
    w->temporary_bytes += bytes;
    w->work.peak_bytes =
        w->temporary_bytes > w->work.peak_bytes ? w->temporary_bytes : w->work.peak_bytes;
    litryn_text_svg_glyphs_release(w);
    w->glyphs = s;
    return LITRYN_OK;
}

/* Where the set holds a glyph drawn in face value `face`, or would: a glyph has one outline
 * whatever the face's role in its text (font_resources.h). */
static entry *glyph_at(const glyph_set *s, litryn_u64 face, litryn_u32 glyph)
{
    return &s->entries[slot(s->entries, s->slots, litryn_font_face_outlines(face), glyph)];
}

static litryn_result glyph_add(writer *w, litryn_u64 value, litryn_u32 glyph)
{
    glyph_set *s = &w->glyphs;
    const litryn_u64 face = face_written(w, value);
    TRY(glyph_room(w));
    entry *e = glyph_at(s, face, glyph);
    if (!e->face)
    {
        if (s->count == w->limits.outlines)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *e = (entry){.face = litryn_font_face_outlines(face), .glyph = glyph};
        ++s->count;
    }
    return LITRYN_OK;
}

/* Page p's glyphs, added to w->glyphs: from its records' lists of what they draw where these hold
 * some (glyphs_from), or each of its draws. */
static litryn_result page_glyphs(writer *w, const litryn_text_display_view *v, size_t p,
                                 bool by_draw)
{
    const litryn_text_display_page_records *r = litryn_text_display_records_at(v, p);
    for (size_t at = 0; at < r->draw_count;)
    {
        const glyph_range range =
            by_draw ? (glyph_range){.draws = r->draw_count - at, .count = r->draw_count - at}
                    : glyphs_from(r, at);
        if (!range.draws || range.draws > r->draw_count - at)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0; k < range.count; ++k)
        {
            if (range.uses)
            {
                TRY(glyph_add(w, range.uses[k] >> 32, (litryn_u32)(range.uses[k] & UINT32_MAX)));
                continue;
            }
            const litryn_text_draw d = litryn_text_display_page_draw(r, at + k);
            TRY(glyph_add(w, d.geometry.face.value, d.geometry.glyph));
        }
        at += range.draws;
    }
    return LITRYN_OK;
}

/* The set in ascending order, each glyph's id its place in it. */
static void glyphs_listed(writer *w)
{
    glyph_set *s = &w->glyphs;
    size_t n = 0;
    for (size_t i = 0; i < s->slots; ++i)
    {
        if (s->entries[i].face)
        {
            s->list[n++] = (litryn_text_svg_glyph){s->entries[i].face, s->entries[i].glyph};
        }
    }
    if (n > 1)
    {
        qsort(s->list, n, sizeof(*s->list), glyph_order);
    }
    for (size_t k = 0; k < n; ++k)
    {
        glyph_at(s, s->list[k].face, (litryn_u32)s->list[k].glyph)->id = k;
    }
}

/* Page p's glyphs alone, listed; with `verify`, those its draws give one by one must be they. */
static litryn_result page_glyphs_listed(writer *w, const litryn_text_display_view *v, size_t p,
                                        bool verify)
{
    glyph_set *s = &w->glyphs;
    if (s->count)
    {
        memset(s->entries, 0, s->slots * sizeof(entry));
        s->count = 0;
    }
    TRY(page_glyphs(w, v, p, false));
    if (verify)
    {
        const size_t given = s->count;
        TRY(page_glyphs(w, v, p, true));
        size_t drawn = 0;
        const litryn_text_display_page_records *r = litryn_text_display_records_at(v, p);
        for (size_t k = 0; k < r->draw_count; ++k)
        {
            const litryn_text_draw d = litryn_text_display_page_draw(r, k);
            entry *e = glyph_at(s, face_written(w, d.geometry.face.value), d.geometry.glyph);
            drawn += !e->id;
            e->id = 1;
        }
        if (s->count != given || drawn != given)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    glyphs_listed(w);
    return LITRYN_OK;
}

/* A line's records written from `started` on: where they stand in the page's paint, and under
 * verify_copies its text from before (line_head.text) checked against them. */
static litryn_result line_done(writer *w, const line_head *head, size_t started)
{
    const litryn_text_svg_paging *paging = w->paging;
    if (!paging)
    {
        return w->status;
    }
    const size_t length = w->bytes.length - started;
    if (head->text && paging->verify_copies &&
        (head->text_length != length ||
         memcmp(head->text, (const unsigned char *)w->bytes.data + started, length)))
    {
        return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_svg_painted_line *line = &w->painted[head - w->heads];
    line->start = started - w->page_start;
    line->end = w->bytes.length - w->page_start;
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
    /* Only a line holding gradient text names a shade (litryn_text_svg_page_heads). */
    const line_head *h = head_at(w, first);
    if (!h)
    {
        return w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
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
        const litryn_text_draw d = litryn_text_display_read_draw(&records, k);
        const litryn_text_draw_style *st = litryn_text_display_read_style(&records, &d);
        if (!st->gradient)
        {
            continue;
        }
        size_t at = 0;
        TRY(litryn_text_svg_text_shade_find(w, v, st->gradient, d.geometry.line, &at));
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
    TRY(litryn_text_svg_page_heads(w, v, p));
    TRY(literal(w, "<g data-lines=\""));
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
    size_t i = first;
    size_t line = litryn_text_display_read_draw(&records, first).geometry.line;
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
            const size_t next = litryn_text_display_read_draw(&records, i).geometry.line;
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
    const line_head *current = NULL;
    size_t started = 0; /* Where the current line's records start in the output. */
    litryn_text_svg_paging *paging = w->paging;
    for (size_t k = first; k < *end; ++k)
    {
        const litryn_text_draw d = litryn_text_display_read_draw(&records, k);
        const litryn_glyph_geometry_glyph *g = &d.geometry;
        const bool starts = !current || g->line != current->line;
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
            if (current)
            {
                TRY(line_done(w, current, started));
                TRY(literal(w, "|"));
            }
            current = head;
            started = w->bytes.length;
            /* A line moved here keeps its text: written as it was, the records skipped. Its
             * glyphs refuse as written ones would: moved alike, their transforms differ from
             * those it was written with by their places alone, which its extent bounds. */
            if (head->copied)
            {
                TRY(litryn_text_svg_append(w, (const char *)head->text, head->text_length));
                const litryn_layout_unit corners[4] = {head->x, head->y, head->right, head->bottom};
                for (size_t e = 0; e < 4; ++e)
                {
                    const double at = (double)corners[e] / 4294967296.0;
                    if (at < -1000000 || at > 1000000)
                    {
                        return w->status = LITRYN_ERROR_LIMIT;
                    }
                }
                w->work.glyphs += head->end - k;
                ++paging->copied_lines;
                k = head->end - 1;
                continue;
            }
            if (paging)
            {
                ++paging->drawn_lines;
            }
        }
        else
        {
            TRY(literal(w, ";"));
        }
        const litryn_text_draw_style *st = litryn_text_display_read_style(&records, &d);
        const litryn_text_display_cluster c =
            litryn_text_display_read_cluster(&records, g->cluster);
        int64_t axis[2];
        int64_t shear[2];
        TRY(paint_axes(st, axis, shear));
        double transform[6];
        TRY(litryn_text_svg_transform(&d, st, transform));
        litryn_u64 fields[RUN_FIELDS] = {0,
                                         face_written(w, g->face.value),
                                         g->glyph,
                                         (litryn_u64)(g->inline_origin - x),
                                         (litryn_u64)(g->block_origin - y),
                                         (litryn_u64)st->materialized_size,
                                         st->size.absolute.numerator,
                                         st->size.absolute.denominator,
                                         st->units_per_em,
                                         g->horizontal_scale_numerator,
                                         g->horizontal_scale_denominator,
                                         g->cluster - cluster,
                                         c.logical_start - logical,
                                         c.logical_length,
                                         st->color,
                                         (litryn_u64)axis[0],
                                         (litryn_u64)axis[1],
                                         (litryn_u64)shear[0],
                                         (litryn_u64)shear[1],
                                         (litryn_u64)st->pen.width,
                                         st->pen.width ? st->pen.color : 0,
                                         st->pen.width ? st->pen.join : 0,
                                         0};
        size_t shade = 0;
        if (st->gradient)
        {
            TRY(litryn_text_svg_text_shade_find(w, v, st->gradient, g->line, &shade));
            fields[RUN_STROKED_FIELDS] = w->text_shades[shade].position;
        }
        TRY(run_record(w, fields, previous, starts));
        ++w->work.glyphs;
    }
    if (current)
    {
        TRY(line_done(w, current, started));
    }
    return literal(w, "\"/>");
}

/* The opening of a page's svg element: its paper's size in CSS pixels and in inches. */
static litryn_result page_svg_open(writer *w, const litryn_page_box *box)
{
    TRY(literal(w, "<svg class=\"page\" xmlns=\"http://www.w3.org/2000/svg\" fill=\"black\" "
                   "fill-rule=\"nonzero\" width=\""));
    TRY(number(w, (double)box->paper_width / 4294967296.0 * 96));
    TRY(literal(w, "\" height=\""));
    TRY(number(w, (double)box->paper_height / 4294967296.0 * 96));
    TRY(literal(w, "\" viewBox=\"0 0 "));
    TRY(number(w, (double)box->paper_width / 4294967296.0));
    TRY(literal(w, " "));
    TRY(number(w, (double)box->paper_height / 4294967296.0));
    return literal(w, "\">");
}

/* A page of a spread in the editor's preview (litryn_text_svg_spread_page): its role and its
 * place in CSS pixels, which the preview's style turns into margins and offsets so that the pages
 * stand side by side while each stays one section in page order. */
static litryn_result spread_attributes(writer *w, const litryn_text_svg_spread_page *place)
{
    if (!place || !place->kind)
    {
        return LITRYN_OK;
    }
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

/* The opening tag of page `number`'s section, but for what its frames add and its end. */
static litryn_result section_open(writer *w, size_t number, litryn_u64 resources,
                                  const litryn_text_svg_spread_page *spread)
{
    TRY(literal(w, "<section data-page=\""));
    TRY(integer(w, number));
    TRY(literal(w, "\" data-resource=\""));
    TRY(integer(w, resources));
    TRY(literal(w, "\""));
    return spread_attributes(w, spread);
}

static litryn_result section_close(writer *w, bool overfull)
{
    TRY(overfull ? literal(w, "<p>Native overfull page; overflow remains visible.</p>")
                 : LITRYN_OK);
    return literal(w, "</section>");
}

size_t litryn_text_svg_font_place(const writer *w, litryn_u64 face,
                                  const litryn_font_resources **in, litryn_u32 *id)
{
    size_t first = 0;
    for (size_t k = 0; k < w->among_count; ++k)
    {
        *in = w->among[k];
        *id = litryn_font_resources_find(*in, (litryn_u32)litryn_font_face_id(face));
        if (*id)
        {
            return first + *id - 1;
        }
        first += litryn_font_resources_count(*in);
    }
    *in = NULL;
    return SIZE_MAX;
}

/* The outlines of the glyphs listed (glyphs_listed): named by face and glyph, or by their place
 * in a page of its own. */
static litryn_result outlines(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw)
{
    const bool proof = w->proof_page != SIZE_MAX;
    litryn_u64 face = 0; /* The last one's by its place among the fonts. */
    for (size_t k = 0; k < w->glyphs.count; ++k)
    {
        const entry e = {w->glyphs.list[k].face, (litryn_u32)w->glyphs.list[k].glyph, k};
        if (!k || e.face != w->glyphs.list[k - 1].face)
        {
            const litryn_font_resources *in;
            litryn_u32 id;
            face = e.face;
            face += w->among ? litryn_text_svg_font_place(w, face, &in, &id) + 1 -
                                   litryn_font_face_id(face)
                             : 0;
        }
        TRY(literal(w, "<path id=\"g"));
        TRY(proof ? integer(w, e.id) : glyph_name(w, &e));
        TRY(literal(w, "\" d=\""));
        bool empty = false;
        TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(face) - 1], e.glyph, &empty));
        const size_t before = w->work.segments;
        litryn_result drawn = LITRYN_OK;
        const bool ok = draw_face_glyph(fonts, face, e.glyph, draw, w, &drawn);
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
    w->work.outlines = w->glyphs.count;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_outlines_element(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                               const litryn_text_svg_glyph *glyphs, size_t count)
{
    for (size_t k = 0; k < count; ++k)
    {
        if (glyphs[k].glyph > UINT32_MAX || (k && glyph_order(&glyphs[k - 1], &glyphs[k]) >= 0))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(glyph_add(w, glyphs[k].face, (litryn_u32)glyphs[k].glyph));
    }
    glyphs_listed(w);
    TRY(literal(w, "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs>"));
    TRY(outlines(w, fonts, draw));
    return literal(w, "</defs></svg>");
}

/* A page alone in a file of its own: its media box, the outlines it draws inside it. */
static litryn_result proof_open(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                hb_draw_funcs_t *draw)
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
    TRY(page_glyphs_listed(w, v, w->proof_page, false));
    TRY(outlines(w, fonts, draw));
    return literal(w, "</defs>");
}

/* What stands on page p, from its first graphic and rule on, which are then the next page's. */
static litryn_result page_paint(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                hb_draw_funcs_t *draw, size_t p, size_t *next_graphic,
                                size_t *next_rule)
{
    const bool proof = w->proof_page != SIZE_MAX;
    const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p);
    const litryn_glyph_geometry_page *page = &held;
    /* Diagnostic line/cluster/logical-start values are page-relative: an
     * earlier insertion shifts document positions without changing this
     * page's paint, so its bytes stay identical across publications. */
    size_t bases[3] = {0};
    size_t run_end = page->first_glyph;
    const bool runs = w->limits.glyph_runs && !proof;
    w->clip_ordinal = w->mask_ordinal = w->gradient_ordinal = 0;
    TRY(svg_mask_regions(w, v, p, *next_graphic));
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
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
    for (size_t i = page->first_glyph; i < page->first_glyph + page->glyph_count; ++i)
    {
        if (i == run_end)
        {
            run_end = run_bases(w, v, p, i, bases);
            TRY(run_end == SIZE_MAX ? w->status : LITRYN_OK);
        }
        const litryn_text_draw drawn = litryn_text_display_read_draw(&records, i);
        const litryn_text_draw *d = &drawn;
        const litryn_glyph_geometry_glyph *g = &d->geometry;
        const litryn_text_draw_style *st = litryn_text_display_read_style(&records, d);
        const litryn_text_display_cluster cluster =
            litryn_text_display_read_cluster(&records, g->cluster);
        while (*next_graphic < w->graphic_count && w->graphics[*next_graphic].page == p &&
               w->graphics[*next_graphic].before_line <= g->line)
        {
            TRY(graphic(w, &w->graphics[(*next_graphic)++]));
        }
        double transform[6];
        TRY(litryn_text_svg_transform(d, st, transform));
        if (runs)
        {
            /* The run's records are written whole, from its headers on. */
            size_t after;
            size_t last;
            TRY(glyph_run(w, v, p, page, i, &run_end, bases, *next_rule, *next_graphic, &after,
                          &last));
            TRY(litryn_text_svg_rules_through(w, v, fonts, p, last, next_rule));
            i = after - 1;
            continue;
        }
        const entry named = {face_written(w, g->face.value), g->glyph, 0};
        TRY(literal(w, "<use href=\"#g"));
        TRY(proof ? integer(w, glyph_at(&w->glyphs, named.face, named.glyph)->id)
                  : glyph_name(w, &named));
        TRY(literal(w, "\" data-draw=\"3 "));
        TRY(integer(w, g->line - bases[0]));
        TRY(literal(w, " "));
        TRY(integer(w, named.face));
        TRY(literal(w, " "));
        TRY(integer(w, g->glyph));
        TRY(literal(w, " "));
        TRY(signed_integer(w, g->inline_origin));
        TRY(literal(w, " "));
        TRY(signed_integer(w, g->block_origin));
        TRY(literal(w, " "));
        TRY(signed_integer(w, st->materialized_size));
        TRY(literal(w, " "));
        TRY(integer(w, st->size.absolute.numerator));
        TRY(literal(w, " "));
        TRY(integer(w, st->size.absolute.denominator));
        TRY(literal(w, " "));
        TRY(integer(w, st->units_per_em));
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
        int64_t axis[2];
        int64_t shear[2];
        TRY(paint_axes(st, axis, shear));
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
        if (st->gradient)
        {
            TRY(glyph_inked(fonts, d, &inked));
        }
        if (st->gradient)
        {
            /* Gradient text (LANGUAGE §5): the glyph's place, unfilled, then its outline in
             * page coordinates filled with its frame's span of the gradient, defined once a
             * page (a gradient in user space under the glyph's own matrix would be the
             * glyph's). */
            TRY(literal(w, " fill=\"none\"/>"));
            TRY(inked ? svg_text_gradient(w, v, fonts, draw, d, st, transform, p) : LITRYN_OK);
        }
        else
        {
            TRY(svg_fill(w, st->color));
            TRY(svg_ink(w, &st->ink, st->ink.flags & LITRYN_INK_OVERPRINT));
            TRY(literal(w, "/>"));
        }
        bool stroked = false;
        TRY(glyph_stroked(fonts, d, st, &stroked));
        if (stroked)
        {
            TRY(svg_text_stroke(w, fonts, draw, d, st, transform,
                                st->pen.ink.flags & LITRYN_INK_OVERPRINT));
        }
        ++w->work.glyphs;
        if (i + 1 == page->first_glyph + page->glyph_count ||
            litryn_text_display_read_draw(&records, i + 1).geometry.line != g->line)
        {
            TRY(litryn_text_svg_rules_through(w, v, fonts, p, g->line, next_rule));
        }
    }
    if (*next_rule < v->rule_count && litryn_text_display_rule_at(v, *next_rule).page == p)
    {
        TRY(litryn_text_svg_rules_through(w, v, fonts, p, SIZE_MAX, next_rule));
    }
    while (*next_graphic < w->graphic_count && w->graphics[*next_graphic].page == p)
    {
        TRY(graphic(w, &w->graphics[(*next_graphic)++]));
    }
    return LITRYN_OK;
}

/* A page's `<svg class="page">` element. */
static litryn_result page_element(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                  hb_draw_funcs_t *draw, size_t p, size_t *next_graphic,
                                  size_t *next_rule)
{
    w->page_start = w->bytes.length;
    TRY(page_svg_open(w, &v->page_boxes[p]));
    TRY(page_paint(w, v, fonts, draw, p, next_graphic, next_rule));
    return literal(w, "</svg>");
}

/* What page p's section says of its frames. */
static litryn_result page_frames(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                 size_t p, size_t next_graphic, size_t next_rule)
{
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(v, p);
    TRY(w->order ? frame_runs(w, v, fonts, &page, p, next_rule) : LITRYN_OK);
    return w->order ? frame_paints(w, p, next_graphic) : LITRYN_OK;
}

/* Page p painted and handed over (litryn_text_svg_paging.page), its bytes then let go. */
static litryn_result page_given(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                hb_draw_funcs_t *draw, size_t p, size_t *next_graphic,
                                size_t *next_rule)
{
    const litryn_text_svg_paging *paging = w->paging;
    const size_t first_graphic = *next_graphic;
    const size_t frames = w->bytes.length;
    TRY(page_frames(w, v, fonts, p, *next_graphic, *next_rule));
    TRY(page_element(w, v, fonts, draw, p, next_graphic, next_rule));
    TRY(page_glyphs_listed(w, v, p, paging->verify_copies));
    const unsigned char *bytes = w->bytes.data;
    const litryn_text_svg_painted_page painted = {
        .page = p,
        .paint = bytes + w->page_start,
        .paint_length = w->bytes.length - w->page_start,
        .frames = bytes + frames,
        .frames_length = w->page_start - frames,
        .glyphs = w->glyphs.list,
        .glyph_count = w->glyphs.count,
        .lines = w->painted,
        .line_count = w->limits.glyph_runs && w->head_view == (const void *)v && w->head_page == p
                          ? w->head_count
                          : 0,
        .graphics = w->graphics + first_graphic,
        .graphic_count = *next_graphic - first_graphic};
    TRY(paging->page(paging->user, &painted));
    w->handed += w->bytes.length - frames;
    w->bytes.length = frames;
    return LITRYN_OK;
}

litryn_result litryn_text_svg_emit(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw)
{
    const bool proof = w->proof_page != SIZE_MAX;
    if (proof)
    {
        TRY(proof_open(w, v, fonts, draw));
    }
    else if (!w->paging)
    {
        for (size_t p = 0; p < v->page_count; ++p)
        {
            TRY(page_glyphs(w, v, p, false));
        }
        glyphs_listed(w);
        TRY(literal(w, "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs>"));
        TRY(outlines(w, fonts, draw));
        TRY(literal(w, "</defs></svg>"));
    }
    w->image_refer = w->paging != NULL;
    if (w->observe)
    {
        w->observe(w->observer, 2);
    }
    size_t next_graphic = 0;
    size_t next_rule = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        if (w->paging)
        {
            TRY(page_given(w, v, fonts, draw, p, &next_graphic, &next_rule));
            continue;
        }
        if (!proof)
        {
            TRY(section_open(w, p, v->resource_namespace, NULL));
            TRY(literal(w, ">"));
            TRY(page_element(w, v, fonts, draw, p, &next_graphic, &next_rule));
            TRY(section_close(w, litryn_text_display_page_at(v, p).overfull));
            continue;
        }
        if (p == w->proof_page)
        {
            TRY(page_paint(w, v, fonts, draw, p, &next_graphic, &next_rule));
            TRY(literal(w, "</svg>"));
            continue;
        }
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
        {
            ++next_graphic;
        }
        while (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == p)
        {
            ++next_rule;
        }
    }
    if (!v->page_count && !w->paging)
    {
        TRY(literal(w, "<p>No laid-out content</p>"));
    }
    return LITRYN_OK;
}

/* A writer of a page's surroundings, appending to the caller's bytes without a limit of its own;
 * `done` gives them back, as they were on failure. */
static writer appending(const litryn_vector *out)
{
    return (writer){.bytes = *out,
                    .limits = {.output_bytes = SIZE_MAX, .storage_bytes = SIZE_MAX},
                    .proof_page = SIZE_MAX};
}

static litryn_result appended(writer *w, litryn_vector *out, litryn_result r)
{
    const size_t before = out->length;
    *out = w->bytes;
    if (r != LITRYN_OK)
    {
        out->length = before;
    }
    return r;
}

litryn_result litryn_text_svg_page_open(litryn_vector *out, size_t number, litryn_u64 resources,
                                        const litryn_text_svg_spread_page *spread,
                                        const unsigned char *frames, size_t frames_length)
{
    if (!out || (frames_length && !frames))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = appending(out);
    litryn_result r = section_open(&w, number, resources, spread);
    r = r == LITRYN_OK ? litryn_text_svg_append(&w, (const char *)frames, frames_length) : r;
    r = r == LITRYN_OK ? literal(&w, ">") : r;
    return appended(&w, out, r);
}

litryn_result litryn_text_svg_page_close(litryn_vector *out, bool overfull)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = appending(out);
    const litryn_result r = section_close(&w, overfull);
    return appended(&w, out, r);
}

litryn_result litryn_text_svg_page_blank(litryn_vector *out, const litryn_page_box *box)
{
    if (!out || !box)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = appending(out);
    litryn_result r = page_svg_open(&w, box);
    r = r == LITRYN_OK ? literal(&w, "</svg>") : r;
    return appended(&w, out, r);
}

bool litryn_text_svg_image_defined(const litryn_text_svg_image *im)
{
    return im && !im->interpolate && im->encoded && im->width && im->height && pixel_file(im);
}

/* A symbol named by the file's digest whose viewBox is its stored pixels. */
static litryn_result image_definition(writer *w, const litryn_text_svg_image *im)
{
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
    return literal(w, "\"/></symbol></defs></svg>");
}

litryn_result litryn_text_svg_image_definition(litryn_vector *out, const litryn_text_svg_image *im)
{
    if (!out || !litryn_text_svg_image_defined(im))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = appending(out);
    const litryn_result r = image_definition(&w, im);
    return appended(&w, out, r);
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

/* Text as a shadow's raster reads it: each face opened once, outlines drawn into segments. */
struct litryn_text_svg_outlines
{
    litryn_allocator allocator;
    const litryn_text_display_view *view; /* Borrowed: a bent rule joins the pieces after it. */
    hb_font_t **fonts;
    size_t faces;
    hb_draw_funcs_t *draw;
    ink_crossings crossings;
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
    litryn_text_svg_crossings_release(&o->crossings, o->allocator);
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
    *o = (litryn_text_svg_outlines){.allocator = a, .view = v, .crossings.room = SIZE_MAX};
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
    const litryn_text_rule rule = litryn_text_display_rule_at(o->view, index);
    const litryn_text_rule *r = &rule;
    if (!litryn_font_face_id(r->face.value) || litryn_font_face_id(r->face.value) > o->faces)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector points;
    litryn_vector kept;
    TRY(litryn_vector_init(&points, o->allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_layout_unit box[4] = {0};
    bool square = true, cut = false;
    litryn_result s = litryn_vector_init(&kept, o->allocator, sizeof(litryn_layout_unit),
                                         _Alignof(litryn_layout_unit));
    s = s == LITRYN_OK ? rule_keep(o->view, index, o->fonts, &o->crossings, &kept, &cut) : s;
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
