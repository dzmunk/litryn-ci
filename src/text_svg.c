#include "text_svg.h"
#include "deflate.h"
#include "effect_raster.h"
#include "font_opentype_internal.h"
#include "icc.h"
#include "jpeg.h"
#include "pdf.h"
#include "png_header.h"
#include "resource_digest.h"
#include "srgb_profile.h"
#include "tiff.h"
#include "turn_map.h"
#include <hb-ot.h>
#include <hb.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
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
    size_t id; /* Dense first-use ordinal: PDF object numbers. */
} entry;

typedef struct writer
{
    litryn_vector bytes;
    litryn_text_svg_limits limits;
    litryn_text_svg_work work;
    litryn_result status;
    int64_t draw_budget;
    size_t temporary_bytes;
    litryn_text_svg_observe_fn observe;
    void *observer;
    const litryn_text_svg_graphic *graphics;
    size_t graphic_count;
    bool pdf;
    /* While a text-stroke's outline is drawn (glyph_stroke_path): its glyph's transform, by which
     * each outline point is written in page coordinates; NULL otherwise. */
    const double *outline_matrix;
    /* While a form's outline is written (its /BBox, pdf_bbox): whether the points it writes are
     * gathered, and their box, x0 y0 x1 y1. */
    bool bounding;
    double bounds[4];
    size_t proof_page; /* SIZE_MAX unless exporting one standalone SVG page. */
    litryn_text_svg_paging *paging;
    const litryn_text_svg_page_extent *bleed;
    const litryn_text_svg_line *order; /* Publications: each global line's owner. */
    /* Composition, per page: ordinals so a page's bytes stay its own in any publication. */
    size_t clip_ordinal, mask_ordinal, gradient_ordinal;
    /* SVG: the page's masks' regions (scope_regions), mask_slots[n] the n-th mask's in
     * mask_regions, while a page with masks is written (svg_mask_regions); NULL otherwise. */
    double *mask_regions;
    size_t *mask_slots;
    size_t mask_region_count, mask_slot_count;
    /* PDF: transparency groups and mask groups are objects, written after the pages. */
    litryn_vector *forms;
    size_t form_count, form_base, next_form, next_state;
    size_t stream_stack[64];
    size_t stream_depth;
    bool effect_stack[64];
    size_t effect_depth;
    /* PDF: the searchable text. Each distinct cluster text has one code in a Type 3 font whose
     * glyphs draw nothing, so the outlines stay what paints and the text is what extracts. */
    litryn_u32 *text_codes; /* Per cluster: code, or UINT32_MAX for none. */
    struct pdf_text_entry *text_entries;
    size_t text_entry_count, text_font_base, text_procedure;
    /* PDF: what the pass before the pages works out. Sizes are in plan_sizes, in field order. */
    const litryn_text_svg_structure *structure;
    size_t *line_scope;   /* Per line: its innermost OPEN record, or SIZE_MAX. */
    size_t *scope_parent; /* Per record: the OPEN enclosing an OPEN, or SIZE_MAX. */
    size_t *page_lines;   /* Lines in reading order, page by page, as the pages count them. */
    size_t *page_cursor;
    struct pdf_fragment *fragments;         /* Link annotations, page by page in reading order. */
    size_t fragment_count, *page_fragments; /* page_fragments[p] is page p's first. */
    size_t annotation_base, destinations_object;
    /* PDF: the structure tree. Content items in stream order, chained per element and per form. */
    struct pdf_item *items;
    size_t item_count, *page_items;
    size_t *tag_first, *tag_last, *tag_next_child, *tag_first_child, *tag_last_child;
    size_t *tag_first_fragment, *fragment_next;
    size_t *form_first, *form_last, *form_mcids;
    struct pdf_kid *kids;
    unsigned char *tag_used;
    size_t struct_root, page_object_base, page_mcid, current_page, mask_depth;
    size_t info_object; /* The identity dictionary, zero when the document has none. */
    /* Print colour (LANGUAGE §5): the document's inks, and what the PDF's paint uses of them,
     * worked out before the pages; the profile's object, zero for device CMYK. */
    const litryn_text_svg_inks *inks;
    bool overprints, lab, registration;
    size_t profile_object;
    /* PDF/X-4 (inks->pdfx, NULL otherwise): the sRGB profile's object, and the XMP metadata's
     * (its length after it), after every other object. */
    const litryn_text_svg_pdfx *pdfx;
    size_t srgb_object, metadata_object;
    /* PDF: a PNG's embedded ICC profiles, two objects each (the stream, its length) from
     * image_profile_base in the PNGs' order; none when no PNG carries one. */
    size_t image_profile_base, image_profile_next;
    /* PDF: per graphic, the first graphic showing the same image (by format, digest and
     * smoothing, and a PDF's page and box), which alone writes its objects; every use names
     * them. Its own index for the first and for what is not an image. */
    size_t *image_first;
    /* Sections paint: a file's picture is placed by <use> of its one definition (image_units). */
    bool image_refer;
    /* PDF bookmarks (LANGUAGE §7): one per titled heading, in reading order, the outline
     * dictionary at outline_object (zero: none) and each item after it, after every other object.
     */
    struct pdf_mark *marks;
    size_t mark_count, outline_object;
    /* Each Formula's MathML as its associated file: a file specification and its stream, in tag
     * order, from mathml_object (zero: none), after the bookmarks. */
    size_t mathml_count, mathml_object;
    size_t plan_sizes[23];
    /* PDF: each placed PDF page's package (pdf.h), read before the pages, the graphic it is, and
     * the first object number its copied objects take, after every other object. */
    litryn_pdf_page *placed;
    size_t *placed_graphic, *placed_first;
    size_t placed_count, placed_capacity, placed_bytes;
    /* Text in a gradient (LANGUAGE §5): each gradient and frame box its glyphs fill with, once,
     * in first-use order (text_shade_find); PDF names each /tg<n>, SVG defines each once a page. */
    struct text_shade *text_shades;
    size_t text_shade_count, text_shade_capacity;
    size_t text_shade_runs; /* Glyph runs (the editor's) that named a shade, numbering them. */
    /* PDF: the compressor every generated stream and image's samples share (made at first use,
     * for the longest stream yet; deflate_bytes its memory), a stream being generated (body, while
     * body_open) and what it compresses to (deflated). */
    litryn_deflate *deflate;
    size_t deflate_bytes;
    litryn_vector body, deflated;
    bool body_open, staging;
} writer;

/* One gradient spanning one box, as a filled shape's would (a graphic record for the shading and
 * gradient writers, its geometry placed in page units), and where SVG last defined it. */
typedef struct text_shade
{
    litryn_text_svg_graphic g;
    size_t gradient; /* The view's, plus one. */
    litryn_layout_unit box[4];
    size_t page, ordinal; /* SIZE_MAX page: not yet defined on any. */
    size_t run, position; /* The editor's: the glyph run naming it last, and its place there. */
} text_shade;

/* Text codes per Type 3 font. Code 0 of each font is used by nothing and is 500 wide: a reader
 * that cannot see inside a Type 3 font guesses its scale from its first width, taking half an em
 * as normal, and word spacing and selection height come out at the real size only if that holds. */
#define PDF_TEXT_CODES 255u

/* One link annotation: what of one line it covers, in that line's own coordinates. */
typedef struct pdf_fragment
{
    size_t link, line;
    litryn_layout_unit left, right;
    /* On a turned table cell's line, how its first cluster stands turned: the cell's lines turn
     * as one block (a whole number of quarter turns), so the fragment's box turns with it. */
    bool turned;
    litryn_glyph_turn turn;
} pdf_fragment;

/* One bookmark: its heading's element, the first line it is read on (SIZE_MAX: none, so no
 * bookmark), and its place among the others, each an index into the marks or SIZE_MAX. */
typedef struct pdf_mark
{
    size_t tag, line;
    size_t parent, first, last, next, previous, descendants;
} pdf_mark;

/* One marked-content sequence that is real content. Its reader finds it by MCID in its stream. */
typedef struct pdf_item
{
    size_t tag, key, page, mcid, form; /* form SIZE_MAX: the page's own stream. */
    size_t next_of_tag, next_of_form;
} pdf_item;

/* One entry of an element's /K, by reading position. */
typedef struct pdf_kid
{
    size_t key, index;
    unsigned char kind; /* 0 content item, 1 element, 2 annotation. */
} pdf_kid;

typedef struct pdf_text_entry
{
    const unsigned char *text;
    size_t length;
    int64_t width; /* Thousandths of an em. */
} pdf_text_entry;

static litryn_result append(writer *w, const char *s, size_t n)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    /* A generated PDF stream being staged (body, deflated) is bounded by storage alone: output
     * is judged on what is written into it. */
    const size_t cap = w->staging ? SIZE_MAX : w->limits.output_bytes;
    if (n > cap - w->bytes.length)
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

static litryn_result literal(writer *w, const char *s)
{
    return append(w, s, strlen(s));
}

/* The decimal digits of n, written backwards to end two at a time; returns their start. */
static char *decimal(char *end, litryn_u64 n)
{
    static const char pairs[] =
        "00010203040506070809101112131415161718192021222324252627282930313233"
        "34353637383940414243444546474849505152535455565758596061626364656667"
        "6869707172737475767778798081828384858687888990919293949596979899";
    while (n >= 100)
    {
        const size_t k = (size_t)(n % 100) * 2;
        n /= 100;
        end -= 2;
        end[0] = pairs[k];
        end[1] = pairs[k + 1];
    }
    if (n >= 10)
    {
        const size_t k = (size_t)n * 2;
        end -= 2;
        end[0] = pairs[k];
        end[1] = pairs[k + 1];
    }
    else
    {
        *--end = (char)('0' + n);
    }
    return end;
}

static litryn_result integer(writer *w, litryn_u64 n)
{
    char b[20]; /* UINT64_MAX has twenty decimal digits. */
    const char *begin = decimal(b + sizeof(b), n);
    return append(w, begin, (size_t)(b + sizeof(b) - begin));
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

static litryn_result signed_integer(writer *w, int64_t n)
{
    if (n < 0)
    {
        TRY(literal(w, "-"));
        return integer(w, (litryn_u64)(-(n + 1)) + 1);
    }
    return integer(w, (litryn_u64)n);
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

/* PDF's shortest form of a decimal with no exponent and no trailing zeros: without a whole part
 * of zero ("0.5" as ".5", "-0.5" as "-.5"; ISO 32000-1 7.3.3). */
static size_t pdf_short(char *text, size_t length)
{
    const size_t sign = length && text[0] == '-';
    if (length >= sign + 2 && text[sign] == '0' && text[sign + 1] == '.')
    {
        memmove(text + sign, text + sign + 1, length - sign - 1);
        --length;
    }
    return length;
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

static litryn_result number(writer *w, double n)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    litryn_text_svg_decimal result;
    w->status =
        w->pdf ? litryn_text_svg_pdf_number(n, &result) : litryn_text_svg_format_number(n, &result);
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    return append(w, result.bytes, result.length);
}

/* Point (x, y), written in a form's outline, widens the box gathered for its /BBox. */
static void bound(writer *w, double x, double y)
{
    if (!w->bounding)
    {
        return;
    }
    double *b = w->bounds;
    b[0] = x < b[0] ? x : b[0];
    b[1] = y < b[1] ? y : b[1];
    b[2] = x > b[2] ? x : b[2];
    b[3] = y > b[3] ? y : b[3];
}

/* Gathering the points a form's outline writes starts from the empty box. */
static void bound_begin(writer *w)
{
    w->bounding = true;
    w->bounds[0] = w->bounds[1] = INFINITY;
    w->bounds[2] = w->bounds[3] = -INFINITY;
}

static void segment(writer *w, const char *op, const float *coords, size_t n)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (w->work.segments == w->limits.segments)
    {
        w->status = LITRYN_ERROR_LIMIT;
        w->draw_budget = 0;
        return;
    }
    ++w->work.segments;
    if (!w->pdf)
    {
        (void)literal(w, op);
    }
    for (size_t i = 0; i < n && w->status == LITRYN_OK; ++i)
    {
        const double *m = w->outline_matrix;
        /* Through the glyph's transform where a stroke's outline is written in page space. */
        (void)number(w, !m             ? coords[i]
                        : (i & 1) == 0 ? m[0] * coords[i] + m[2] * coords[i + 1] + m[4]
                                       : m[1] * coords[i - 1] + m[3] * coords[i] + m[5]);
        (void)literal(w, " ");
    }
    for (size_t i = 0; !w->outline_matrix && i + 1 < n; i += 2)
    {
        bound(w, coords[i], coords[i + 1]);
    }
    if (w->pdf)
    {
        const char *operator_name = *op == 'M'   ? "m\n"
                                    : *op == 'L' ? "l\n"
                                    : *op == 'C' ? "c\n"
                                                 : "h\n";
        (void)literal(w, operator_name);
    }
    if (w->status != LITRYN_OK)
    {
        w->draw_budget = 0;
    }
}

static void move(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float c[] = {x, y};
    segment(d, "M", c, 2);
}

static void line(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float c[] = {x, y};
    segment(d, "L", c, 2);
}

static void quad(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                 float b, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    writer *w = d;
    if (w->pdf)
    {
        if (w->status != LITRYN_OK)
        {
            return;
        }
        if (w->work.segments == w->limits.segments)
        {
            w->status = LITRYN_ERROR_LIMIT;
            w->draw_budget = 0;
            return;
        }
        ++w->work.segments;
        /* Exact quadratic-to-cubic algebra in binary64; no intermediate float
         * truncation. This changes only downstream proof path serialization. */
        const double c[] = {s->current_x + 2.0 / 3.0 * ((double)x - s->current_x),
                            s->current_y + 2.0 / 3.0 * ((double)y - s->current_y),
                            a + 2.0 / 3.0 * ((double)x - a),
                            b + 2.0 / 3.0 * ((double)y - b),
                            a,
                            b};
        const double *m = w->outline_matrix;
        for (size_t i = 0; i < 6 && w->status == LITRYN_OK; ++i)
        {
            (void)number(w, !m             ? c[i]
                            : (i & 1) == 0 ? m[0] * c[i] + m[2] * c[i + 1] + m[4]
                                           : m[1] * c[i - 1] + m[3] * c[i] + m[5]);
            (void)literal(w, " ");
        }
        for (size_t i = 0; !m && i < 6; i += 2)
        {
            bound(w, c[i], c[i + 1]);
        }
        (void)literal(w, "c\n");
        if (w->status != LITRYN_OK)
        {
            w->draw_budget = 0;
        }
        return;
    }
    float c[] = {x, y, a, b};
    segment(d, "Q", c, 4);
}

static void cubic(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, float x, float y, float a,
                  float b, float c, float e, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    float v[] = {x, y, a, b, c, e};
    segment(d, "C", v, 6);
}

static void close_path(hb_draw_funcs_t *f, void *d, hb_draw_state_t *s, void *u)
{
    (void)f;
    (void)s;
    (void)u;
    segment(d, "Z", NULL, 0);
}

static int64_t *budget(hb_draw_funcs_t *f, void *d, void *u)
{
    (void)f;
    (void)u;
    return &((writer *)d)->draw_budget;
}

static size_t slot(entry *entries, size_t count, litryn_u64 face, litryn_u32 glyph)
{
    size_t at = (size_t)((face * UINT64_C(11400714819323198485)) ^ glyph) & (count - 1);
    while (entries[at].face && (entries[at].face != face || entries[at].glyph != glyph))
    {
        at = (at + 1) & (count - 1);
    }
    return at;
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
            TRY(append(w, output, used));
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

/* Whether a radial gradient's geometry (gradient_geometry's) is a circle: its radii (r, 0) and
 * (0, r). Only a placed SVG's can be an ellipse; a circle is written without a map. */
static bool radial_round(const double geometry[6])
{
    return geometry[3] == 0 && geometry[4] == 0 && geometry[2] == geometry[5];
}

/* A graphic's gradient geometry in the page's inches: a linear one's start and end; a radial
 * one's centre and the images of its unit circle's radii (litryn_text_svg_gradient.geometry). */
static void gradient_geometry(const litryn_text_svg_graphic *g, double out[6])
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

static double gradient_at(const litryn_text_svg_gradient *gradient, size_t i)
{
    return (double)gradient->stops[i].at.numerator / (double)gradient->stops[i].at.denominator;
}

/* Channel `c` (red, green, blue) of a stop's sRGB. */
static unsigned stop_channel(const litryn_gradient_stop *stop, size_t c)
{
    return stop->rgb >> (16 - 8 * c) & 0xffu;
}

static litryn_result svg_ink(writer *w, const litryn_ink *ink, bool overprint);

/* `<defs>` holding the gradient a shape's fill names, `litryn-gradient-PAGE-N`. */
static litryn_result svg_gradient(writer *w, const litryn_text_svg_graphic *g)
{
    double geometry[6];
    gradient_geometry(g, geometry);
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
            TRY(append(w, unit[i == 2].bytes, unit[i == 2].length));
        }
        TRY(literal(w, "\" gradientTransform=\"matrix("));
        static const size_t order[6] = {2, 3, 4, 5, 0, 1};
        for (size_t i = 0; i < 6; ++i)
        {
            TRY(literal(w, i ? " " : ""));
            TRY(append(w, values[order[i]].bytes, values[order[i]].length));
        }
        TRY(literal(w, ")"));
    }
    else
    {
        for (size_t i = 0; i < (g->gradient.radial ? 3u : 4u); ++i)
        {
            TRY(literal(w, g->gradient.radial ? radial[i] : linear[i]));
            TRY(append(w, values[i].bytes, values[i].length));
        }
    }
    TRY(literal(w, "\">"));
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < g->gradient.count; ++i)
    {
        litryn_text_svg_decimal offset;
        TRY(litryn_text_svg_format_number(gradient_at(&g->gradient, i), &offset));
        TRY(literal(w, "<stop offset=\""));
        TRY(append(w, offset.bytes, offset.length));
        TRY(literal(w, "\" stop-color=\"#"));
        for (size_t c = 0; c < 3; ++c)
        {
            const unsigned channel = stop_channel(&g->gradient.stops[i], c);
            const char pair[] = {hex[channel >> 4], hex[channel & 15]};
            TRY(append(w, pair, 2));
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
        TRY(append(w, pair, 2));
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
        TRY(append(w, text.bytes, text.length));
        TRY(literal(w, i == 0   ? "\" height=\""
                       : i == 1 ? "\" transform=\"matrix("
                       : i == 7 ? ")\""
                                : " "));
    }
    return LITRYN_OK;
}

/* A file's pixels: a JPEG's, PNG's or TIFF's. */
static bool pixel_file(const litryn_text_svg_image *im)
{
    return im->format == LITRYN_TEXT_SVG_JPEG || im->format == LITRYN_TEXT_SVG_PNG ||
           im->format == LITRYN_TEXT_SVG_TIFF;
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
        TRY(append(w, pair, 2));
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
        TRY(append(w, pair, 2));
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
        TRY(append(w, coordinates[i].bytes, coordinates[i].length));
        TRY(literal(w, "\""));
    }
    TRY(literal(w, " viewBox=\""));
    for (size_t i = 0; i < 4; ++i)
    {
        if (i)
        {
            TRY(literal(w, " "));
        }
        TRY(append(w, coordinates[i].bytes, coordinates[i].length));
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
            TRY(append(w, coordinates[i + 4].bytes, coordinates[i + 4].length));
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
    return append(w, text.bytes, text.length);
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

/* The blend modes' names, in litryn_text_svg_scope.blend order: CSS's, and PDF's (ISO 32000-1
 * 11.3.5), which define each the same way. */
#define BLEND_MODES 16u
static const char *const css_blends[BLEND_MODES] = {
    "normal",      "multiply",   "screen",     "overlay",    "darken",     "lighten",
    "color-dodge", "color-burn", "hard-light", "soft-light", "difference", "exclusion",
    "hue",         "saturation", "color",      "luminosity"};
static const char *const pdf_blends[BLEND_MODES] = {
    "Normal",     "Multiply",   "Screen",    "Overlay",   "Darken",     "Lighten",
    "ColorDodge", "ColorBurn",  "HardLight", "SoftLight", "Difference", "Exclusion",
    "Hue",        "Saturation", "Color",     "Luminosity"};

/* A scope PDF paints as a transparency group: a mask, an opacity, a blend, or the isolation SVG
 * gives a clipped group with a blend inside. */
static bool scope_group(const litryn_text_svg_scope *scope)
{
    return scope->mask || scope->opacity != LITRYN_AFFINE_ONE || scope->blend || scope->isolated;
}

/* Room a form's /BBox or a mask's region leaves past what it bounds in page space, an inch
 * (pdf_bbox, scope_regions). */
#define FORM_ROOM 1.0

/* The transparency groups and masks among `graphics`: PDF's forms and graphics states, assigned in
 * stream order so object 3 can name them all, and scope_regions' regions. */
static size_t scope_forms(const litryn_text_svg_graphic *graphics, size_t count)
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
static litryn_result scope_regions(const writer *w, const litryn_text_display_view *v, size_t first,
                                   size_t end, size_t *masks, double *regions, size_t region_count)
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

/* The rectangle an outside stroke's clip starts from (LANGUAGE §5): the outline's extent
 * widened by four widths on every side, beyond the miter of a stroke twice as wide at limit 4. */
static void stroke_room(const litryn_text_svg_graphic *g, litryn_path_segment out[5])
{
    const int64_t room = 4 * g->stroke;
    (void)litryn_path_rectangle_segments(g->left - room, g->top - room, g->right + room,
                                         g->bottom + room, out);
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
        TRY(append(w, limit.bytes, limit.length));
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
            TRY(append(w, length.bytes, length.length));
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

/* A mask's region, the rest of its element (scope_regions): rounded outward to thousandths of an
 * inch, or nothing at all for an empty one, whose group shows nothing. */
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

static void mask_regions_release(writer *w)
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
    mask_regions_release(w);
    size_t end = first, masks = 0;
    while (end < w->graphic_count && w->graphics[end].page == p)
    {
        masks += w->graphics[end++].op == LITRYN_TEXT_SVG_MASK_OPEN;
    }
    if (!masks)
    {
        return LITRYN_OK;
    }
    const size_t regions = scope_forms(w->graphics + first, end - first);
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
    return scope_regions(w, v, first, end, w->mask_slots, w->mask_regions, regions);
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
            TRY(append(w, width.bytes, width.length));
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
    TRY(append(w, coordinates[0].bytes, coordinates[0].length));
    TRY(literal(w, " "));
    TRY(append(w, coordinates[1].bytes, coordinates[1].length));
    TRY(literal(w, " L "));
    TRY(append(w, coordinates[2].bytes, coordinates[2].length));
    TRY(literal(w, " "));
    TRY(append(w, coordinates[g->line ? 3 : 1].bytes, coordinates[g->line ? 3 : 1].length));
    if (!g->line)
    {
        TRY(literal(w, " L "));
        TRY(append(w, coordinates[2].bytes, coordinates[2].length));
        TRY(literal(w, " "));
        TRY(append(w, coordinates[3].bytes, coordinates[3].length));
        TRY(literal(w, " L "));
        TRY(append(w, coordinates[0].bytes, coordinates[0].length));
        TRY(literal(w, " "));
        TRY(append(w, coordinates[3].bytes, coordinates[3].length));
        TRY(literal(w, " Z"));
    }
    TRY(literal(w, g->line ? "\" fill=\"none\" stroke=\"" : "\" fill=\""));
    TRY(shape_fill(w, g));
    if (g->line)
    {
        TRY(literal(w, "\" stroke-width=\""));
        TRY(append(w, coordinates[4].bytes, coordinates[4].length));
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

static litryn_result pdf_numbers(writer *w, const double *values, size_t count);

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
    return append(w, text, w->pdf ? pdf_short(text, (size_t)n) : (size_t)n);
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

static litryn_result ink_components(writer *w, const litryn_ink *ink)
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
static litryn_result pdf_color(writer *w, litryn_u32 rgb, const litryn_ink *ink, bool stroke)
{
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            TRY(ink_components(w, ink));
            return literal(w, stroke ? "G\n" : "g\n");
        case LITRYN_INK_CMYK:
            /* DeviceCMYK always, which a profile characterises as the output intent: nonzero
             * overprint mode applies to it alone. */
            TRY(ink_components(w, ink));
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
                TRY(pdf_numbers(w, channels, 3));
                return literal(w, stroke ? "SCN\n" : "scn\n");
            }
            TRY(pdf_numbers(w, channels, 3));
            return literal(w, stroke ? "RG\n" : "rg\n");
        }
    }
    TRY(ink_components(w, ink));
    return literal(w, stroke ? "SCN\n" : "scn\n");
}

/* The one colour space transparency blends in (OUTPUT, Print colour): DeviceCMYK, as
 * the output intent characterises it, when the document has a CMYK profile, so K100 text on a
 * page that blends stays K alone; otherwise DeviceRGB, as SVG and the preview blend. A page that
 * blends and every isolated group not left to its parent's space take it. */
static const char *pdf_blend_space(const writer *w)
{
    return w->profile_object ? "/DeviceCMYK" : "/DeviceRGB";
}

/* The built-in black (LANGUAGE §5): K100, what text with no colour is in. */
static const litryn_ink black_ink = {.space = LITRYN_INK_CMYK,
                                     .flags = LITRYN_INK_BLACK,
                                     .value = {0, 0, 0, LITRYN_INK_ONE}};

/* Whether text in a colour overprints its fill (LANGUAGE §5): as its `overprint` says where
 * written (folded into its ink by typography), else in the built-in black, by default or named. */
static bool text_overprints(litryn_u32 color, const litryn_ink *ink)
{
    return (ink->flags & LITRYN_INK_OVERPRINT) ||
           (!(ink->flags & LITRYN_INK_KNOCKOUT) && (!color || (ink->flags & LITRYN_INK_BLACK)));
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
    TRY(append(w, fill, 6));
    return literal(w, "\"");
}

/* Fill color for what follows, inside a q ... Q. Absent, the page's black stands. */
static litryn_result pdf_fill(writer *w, litryn_u32 color, const litryn_ink *ink)
{
    if (!color)
    {
        return LITRYN_OK;
    }
    return pdf_color(w, color, ink, false);
}

/* Glyph `glyph` of face value `face` drawn through `draw`, a variable face's instance at its
 * coordinates (font_resources.h); *status is the instance's opening. */
static bool draw_face_glyph(hb_font_t *const *fonts, litryn_u64 face, litryn_u32 glyph,
                            hb_draw_funcs_t *draw, void *data, litryn_result *status)
{
    hb_font_t *base = fonts[litryn_font_face_id(face) - 1], *font = NULL;
    *status = litryn_font_opentype_instance(base, face, &font);
    if (*status != LITRYN_OK)
    {
        return false;
    }
    const bool ok = hb_font_draw_glyph_or_fail(font, glyph, draw, data);
    litryn_font_opentype_release(base, font);
    return ok;
}

/* Whether glyph d of style st is stroked (LANGUAGE §5, `text-stroke`): a pen, a size and an
 * outline. */
static litryn_result glyph_stroked(hb_font_t **fonts, const litryn_text_draw *d,
                                   const litryn_text_draw_style *st, bool *stroked)
{
    *stroked = false;
    if (!st->stroke_width || !st->materialized_size)
    {
        return LITRYN_OK;
    }
    bool empty = false;
    TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                   d->geometry.glyph, &empty));
    *stroked = !empty;
    return LITRYN_OK;
}

/* A text-stroke's outline: glyph d's outline through its transform, written in page coordinates,
 * so the pen that strokes it is a page-space width whatever the glyph's own horizontal scale or
 * turn (the coordinator's decision). */
static litryn_result glyph_stroke_path(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                       const litryn_text_draw *d, const double transform[6])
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
static litryn_result text_shade_find(writer *w, const litryn_text_display_view *v, litryn_u32 index,
                                     size_t line, size_t *out)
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

static void text_shades_release(writer *w)
{
    litryn_deallocate(w->bytes.allocator, w->text_shades,
                      w->text_shade_capacity * sizeof(text_shade), _Alignof(text_shade));
    w->temporary_bytes -= w->text_shade_capacity * sizeof(text_shade);
    w->text_shades = NULL;
    w->text_shade_count = w->text_shade_capacity = 0;
}

/* Whether glyph d is drawn at all: a space has no outline, and in a gradient fills nothing. */
static litryn_result glyph_inked(hb_font_t **fonts, const litryn_text_draw *d, bool *inked)
{
    bool empty = false;
    TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                   d->geometry.glyph, &empty));
    *inked = !empty;
    return LITRYN_OK;
}

/* A text-stroke's pen, then S and the state its colour opened: its width, its join and SVG's
 * miter limit of 4. */
static litryn_result pdf_text_stroke(writer *w, const litryn_text_draw_style *st)
{
    TRY(number(w, (double)st->stroke_width / 4294967296.0));
    TRY(literal(w, " w "));
    TRY(integer(w, st->stroke_join));
    return literal(w, " j 4 M S Q\n");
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
    TRY(glyph_stroke_path(w, fonts, draw, d, transform));
    TRY(literal(w, "\" fill=\"none\" stroke=\"#"));
    TRY(append(w, color, 6));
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
    TRY(text_shade_find(w, v, st->gradient, d->geometry.line, &k));
    text_shade *t = &w->text_shades[k];
    if (t->page != p)
    {
        t->g.page = p;
        TRY(svg_gradient(w, &t->g));
        t->page = p;
        t->ordinal = w->gradient_ordinal;
    }
    TRY(literal(w, "<path data-text-gradient=\"\" d=\""));
    TRY(glyph_stroke_path(w, fonts, draw, d, transform));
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

static litryn_text_draw draw_on(const litryn_text_display_view *v, size_t p, size_t i);
static litryn_text_draw_style style_on(const litryn_text_display_view *v, size_t p, size_t i);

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
 * decoration's are cut (cli/native_scene.c svg_band_keep): across each glyph of its line from the
 * least to the greatest u where the glyph's own outline meets the rule's band, widened by the
 * band's thickness on either side. Into `spans` (pairs of layout units, ascending and apart, within
 * the rule) the parts kept; *cut false, and `spans` empty, where no glyph meets the band. The
 * band is the rule's in line space, a turned cell's glyphs mapped back through its turn, so every
 * writer and the effect raster cut it alike. */
static litryn_result rule_keep(const litryn_text_display_view *v, size_t i, hb_font_t *const *fonts,
                               litryn_vector *spans, bool *cut)
{
    const litryn_text_rule *r = &v->rules[i];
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
    const litryn_text_display_page_records *page = &v->page_records[r->page];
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
    return i && i < v->rule_count && litryn_text_rule_joins(&v->rules[i - 1], &v->rules[i]);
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
    const litryn_text_rule *r = &v->rules[i];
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
            TRY(rule_corners(&v->rules[k + 1], font, next));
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
            TRY(rule_corners(&v->rules[k - 1], font, before));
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
    const litryn_text_rule *r = &v->rules[i];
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
            TRY(append(w, x.bytes, x.length));
            TRY(literal(w, " "));
            TRY(append(w, y.bytes, y.length));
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
        TRY(append(w, c[corners[i][0]].bytes, c[corners[i][0]].length));
        TRY(literal(w, " "));
        TRY(append(w, c[corners[i][1]].bytes, c[corners[i][1]].length));
    }
    return LITRYN_OK;
}

/* A rule in SVG; in a gradient (LANGUAGE §5), its line's shade, defined the first time page p
 * names it, as gradient text's is. */
static litryn_result svg_rule(writer *w, const litryn_text_display_view *v, size_t index,
                              hb_font_t **fonts, size_t p)
{
    const litryn_text_rule *r = &v->rules[index];
    if (rule_continues(v, index))
    {
        return LITRYN_OK; /* Its outline is its first piece's. */
    }
    text_shade *t = NULL;
    if (r->gradient)
    {
        size_t k = 0;
        TRY(text_shade_find(w, v, r->gradient, r->line, &k));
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
    const litryn_text_rule *r = &v->rules[index];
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
        TRY(text_shade_find(w, v, r->gradient, r->line, &k));
        TRY(literal(w, "q "));
    }
    else
    {
        TRY(literal(w, "q\n"));
        TRY(pdf_fill(w, r->color, &r->ink));
    }
    if (!points)
    {
        TRY(pdf_numbers(w, box, 4));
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
            TRY(pdf_numbers(w, point, 2));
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
static litryn_result rules_through(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   size_t page, size_t line, size_t *next)
{
    while (*next < v->rule_count && v->rules[*next].page == page && v->rules[*next].line <= line)
    {
        TRY(w->pdf ? pdf_rule(w, v, *next, fonts) : svg_rule(w, v, *next, fonts, page));
        ++*next;
    }
    return LITRYN_OK;
}

/* Draw i, cluster i and style i of a display, on page p: read through the page's records. */
static litryn_text_draw draw_on(const litryn_text_display_view *v, size_t p, size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return litryn_text_display_page_draw(r, i - r->first_draw);
}

static litryn_text_display_cluster cluster_on(const litryn_text_display_view *v, size_t p, size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return litryn_text_display_page_cluster(r, i - r->first_cluster);
}

static litryn_text_draw_style style_on(const litryn_text_display_view *v, size_t p, size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return r->styles[i - r->first_style];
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
    if (!rule_skips(&v->rules[i]))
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
        for (; rule < v->rule_count && v->rules[rule].page == p && v->rules[rule].line == l; ++rule)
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

/* The smallest line, cluster and logical start among one run's draws, returning the run's
 * end: a run is the consecutive draws of one frame on a page (the whole page when lines
 * have no owner). Painted diagnostics are relative to their run, so an unchanged page keeps
 * identical bytes when earlier text of any story moves, though it paints several stories. */
static size_t run_bases(const litryn_text_display_view *v, const litryn_text_svg_line *order,
                        const litryn_glyph_geometry_page *page, size_t first, size_t bases[3])
{
    const size_t end = page->first_glyph + page->glyph_count;
    bases[0] = bases[1] = bases[2] = SIZE_MAX;
    if (first >= end)
    {
        return end;
    }
    const size_t p = (size_t)(page - v->pages);
    const unsigned paint = order ? order[draw_on(v, p, first).geometry.line].paint : 0;
    size_t i = first;
    for (; i < end; ++i)
    {
        const litryn_text_draw drawn = draw_on(v, p, i);
        if (order && order[drawn.geometry.line].paint != paint)
        {
            break;
        }
        const litryn_glyph_geometry_glyph *g = &drawn.geometry;
        const size_t start = cluster_on(v, p, g->cluster).logical_start;
        bases[0] = g->line < bases[0] ? g->line : bases[0];
        bases[1] = g->cluster < bases[1] ? g->cluster : bases[1];
        bases[2] = start < bases[2] ? start : bases[2];
    }
    return i;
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
    return append(w, text, n);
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
 * must follow what emit() below writes between the opening and closing page element. */
/* A page's paint key: first what its glyph records do not hold (its box, its lines' paint order,
 * which splits its runs, its rules and graphics), then its glyphs, each relative to its run. */
static litryn_result page_key_rest(const litryn_text_display_view *v,
                                   const litryn_text_svg_line *order, size_t p, size_t next_graphic,
                                   size_t next_rule, const litryn_text_svg_graphic *graphics,
                                   size_t graphic_count, litryn_vector *key)
{
    const size_t start = key->length;
    const litryn_glyph_geometry_page *page = &v->pages[p];
    const litryn_page_box *box = &v->page_boxes[p];
    KEY((litryn_u64)box->paper_width, (litryn_u64)box->paper_height, box->source_page,
        page->glyph_count, order != NULL, page->line_count);
    for (size_t l = page->first_line; order && l < page->first_line + page->line_count; ++l)
    {
        KEY(order[l].paint);
        if (v->gradient_count)
        {
            /* What a gradient colour of its text spans: its frame's box (text_shade_find). */
            KEY((litryn_u64)order[l].box[0], (litryn_u64)order[l].box[1],
                (litryn_u64)order[l].box[2], (litryn_u64)order[l].box[3]);
        }
    }
    /* A rule writes its global line, and a graphic its source index: both stay exact. */
    for (size_t i = next_rule; i < v->rule_count && v->rules[i].page == p; ++i)
    {
        const litryn_text_rule *r = &v->rules[i];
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
static litryn_result page_key_glyphs(const litryn_text_display_view *v,
                                     const litryn_text_svg_line *order, size_t p,
                                     const litryn_text_svg_paging *paging, litryn_vector *key)
{
    const litryn_glyph_geometry_page *page = &v->pages[p];
    size_t bases[3] = {0};
    size_t run_end = page->first_glyph;
    const size_t end = page->first_glyph + page->glyph_count;
    for (size_t i = page->first_glyph; i < end;)
    {
        if (i == run_end)
        {
            run_end = run_bases(v, order, page, i, bases);
        }
        const size_t line = draw_on(v, p, i).geometry.line;
        litryn_i64 x = INT64_MAX;
        litryn_i64 y = INT64_MAX;
        size_t cluster = SIZE_MAX;
        size_t logical = SIZE_MAX;
        size_t j = i;
        for (; j < end; ++j)
        {
            const litryn_glyph_geometry_glyph g = draw_on(v, p, j).geometry;
            if (g.line != line)
            {
                break;
            }
            const size_t start = cluster_on(v, p, g.cluster).logical_start;
            x = g.inline_origin < x ? g.inline_origin : x;
            y = g.block_origin < y ? g.block_origin : y;
            cluster = g.cluster < cluster ? g.cluster : cluster;
            logical = start < logical ? start : logical;
        }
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

/* The faces and glyphs of a display's draws in draw order, as many times as each page's records
 * name them: a page whose records are a chunk names each of its glyphs once, in its first-use
 * order (litryn_text_display_page_glyphs), which leaves the display's first-use order the same.
 * When the pages' draws do not follow one another in page order, they are read draw by draw. */
typedef struct glyph_walk
{
    const litryn_text_display_view *v;
    size_t page, k, draw;
    bool started, by_draw;
    const litryn_u64 *uses;
    size_t use_count;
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
            const litryn_text_display_page_records *r = &v->page_records[p];
            g->by_draw = r->first_draw != expected || r->draw_count > v->draw_count - expected;
            expected += g->by_draw ? 0 : r->draw_count;
        }
        g->by_draw = g->by_draw || expected != v->draw_count;
        g->page = 0;
        g->k = 0;
        g->uses = NULL;
        g->use_count = SIZE_MAX;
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
    for (; g->page < v->page_count; ++g->page, g->k = 0, g->use_count = SIZE_MAX)
    {
        const litryn_text_display_page_records *r = &v->page_records[g->page];
        if (g->use_count == SIZE_MAX &&
            !litryn_text_display_page_glyphs(r, &g->uses, &g->use_count))
        {
            g->uses = NULL;
            g->use_count = r->draw_count;
        }
        if (g->k < g->use_count)
        {
            const size_t k = g->k++;
            if (g->uses)
            {
                *face = g->uses[k] >> 32;
                *glyph = (litryn_u32)(g->uses[k] & UINT32_MAX);
            }
            else
            {
                const litryn_text_draw d = litryn_text_display_page_draw(r, k);
                *face = d.geometry.face.value;
                *glyph = d.geometry.glyph;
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
        paging->line_texts[2 * line] = started;
        paging->line_texts[2 * line + 1] = w->bytes.length;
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
    for (size_t k = first; k < end; ++k)
    {
        const litryn_text_draw d = draw_on(v, p, k);
        const litryn_text_draw_style st = style_on(v, p, d.style);
        if (!st.gradient)
        {
            continue;
        }
        size_t at = 0;
        TRY(text_shade_find(w, v, st.gradient, d.geometry.line, &at));
        text_shade *t = &w->text_shades[at];
        if (t->run == run)
        {
            continue;
        }
        t->run = run;
        t->position = ++count;
        TRY(literal(w, count == 1 ? "\" data-gradients=\"" : ";"));
        double geometry[6];
        gradient_geometry(&t->g, geometry); /* The text's own: a circle, if radial. */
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
            TRY(append(w, color, 8));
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
    TRY(literal(w, "<g data-lines=\""));
    size_t i = first;
    size_t line = draw_on(v, p, first).geometry.line;
    for (bool more = true; more;)
    {
        litryn_i64 x = INT64_MAX;
        litryn_i64 y = INT64_MAX;
        size_t cluster = SIZE_MAX;
        size_t logical = SIZE_MAX;
        size_t j = i;
        for (; j < stop; ++j)
        {
            const litryn_text_draw d = draw_on(v, p, j);
            const litryn_glyph_geometry_glyph *g = &d.geometry;
            if (g->line != line)
            {
                break;
            }
            const size_t start = cluster_on(v, p, g->cluster).logical_start;
            x = g->inline_origin < x ? g->inline_origin : x;
            y = g->block_origin < y ? g->block_origin : y;
            cluster = g->cluster < cluster ? g->cluster : cluster;
            logical = start < logical ? start : logical;
        }
        if (i != first)
        {
            TRY(literal(w, ";"));
        }
        if (i == *frame_end)
        {
            *frame_end = run_bases(v, w->order, page, i, bases);
        }
        TRY(integer(w, line - bases[0]));
        TRY(literal(w, ","));
        TRY(signed_integer(w, x));
        TRY(literal(w, ","));
        TRY(signed_integer(w, y));
        TRY(literal(w, ","));
        TRY(integer(w, cluster - bases[1]));
        TRY(literal(w, ","));
        TRY(integer(w, logical - bases[2]));
        *last = line;
        i = j;
        more = i < stop;
        if (more)
        {
            const size_t next = draw_on(v, p, i).geometry.line;
            /* A strike rule after this line, or a graphic before the next, ends the run. */
            for (size_t k = next_rule;
                 more && k < v->rule_count && v->rules[k].page == p && v->rules[k].line <= line;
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
        const litryn_text_draw_style st = style_on(v, p, d.style);
        const litryn_text_display_cluster c = cluster_on(v, p, g->cluster);
        int64_t axis[2], shear[2];
        TRY(paint_axes(&st, axis, shear));
        double transform[6];
        TRY(litryn_text_svg_transform(&d, &st, transform));
        const bool starts = g->line != current;
        if (starts)
        {
            /* The line's smallest values again: its header's. */
            x = y = INT64_MAX;
            cluster = logical = SIZE_MAX;
            for (size_t m = k; m < *end; ++m)
            {
                const litryn_text_draw e = draw_on(v, p, m);
                if (e.geometry.line != g->line)
                {
                    break;
                }
                const size_t start = cluster_on(v, p, e.geometry.cluster).logical_start;
                x = e.geometry.inline_origin < x ? e.geometry.inline_origin : x;
                y = e.geometry.block_origin < y ? e.geometry.block_origin : y;
                cluster = e.geometry.cluster < cluster ? e.geometry.cluster : cluster;
                logical = start < logical ? start : logical;
            }
            if (current != SIZE_MAX)
            {
                TRY(line_done(w, current, started, shaded));
                TRY(literal(w, "|"));
            }
            current = g->line;
            started = w->bytes.length;
            shaded = false;
            for (size_t m = k; m < *end && !shaded; ++m)
            {
                const litryn_text_draw e = draw_on(v, p, m);
                shaded = e.geometry.line == g->line && style_on(v, p, e.style).gradient;
                m = e.geometry.line == g->line ? m : *end;
            }
            /* A line moved here keeps its text: written as it was, the records skipped. */
            const litryn_text_svg_line_text *copy =
                paging && paging->copies && !shaded ? &paging->copies[g->line] : NULL;
            if (copy && copy->bytes && !paging->verify_copies)
            {
                TRY(append(w, (const char *)copy->bytes, copy->length));
                size_t m = k;
                while (m < *end && draw_on(v, p, m).geometry.line == g->line)
                {
                    /* Its glyphs refuse as written ones would: moved, each transform is new. */
                    const litryn_text_draw e = draw_on(v, p, m);
                    const litryn_text_draw_style est = style_on(v, p, e.style);
                    TRY(litryn_text_svg_transform(&e, &est, transform));
                    ++m;
                    ++w->work.glyphs;
                }
                ++paging->copied_lines;
                k = m - 1;
                continue;
            }
        }
        else
        {
            TRY(literal(w, ";"));
        }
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
            TRY(text_shade_find(w, v, st.gradient, g->line, &shade));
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

static litryn_result pdf_image_index(writer *w);
static void pdf_image_index_release(writer *w);

/* Each file's picture placed by <use> (image_referred), in its own element after the outline
 * definitions: a symbol named by its digest whose viewBox is its stored pixels, in first-use
 * order over every graphic of the publication, so retaining pages changes neither its place nor
 * its bytes, which its digest alone decides. */
static litryn_result image_definitions(writer *w, litryn_vector *units)
{
    TRY(pdf_image_index(w));
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        if (!image_referred(w, im) || w->image_first[i] != i)
        {
            continue;
        }
        litryn_text_svg_image_unit unit = {.start = w->bytes.length};
        memcpy(unit.digest, im->digest, sizeof(unit.digest));
        const char *const parts[] = {
            "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs><symbol id=\"",
            "\" viewBox=\"0 0 ",
            " ",
            "\" preserveAspectRatio=\"none\"><image width=\"",
            "\" height=\"",
            "\" style=\"image-orientation:none\" preserveAspectRatio=\"none\" href=\""};
        r = literal(w, parts[0]);
        r = r == LITRYN_OK ? image_id(w, im->digest) : r;
        const uint32_t sizes[] = {im->width, im->height, im->width, im->height};
        for (size_t k = 0; r == LITRYN_OK && k < 4; ++k)
        {
            r = literal(w, parts[k + 1]);
            r = r == LITRYN_OK ? integer(w, sizes[k]) : r;
        }
        r = r == LITRYN_OK ? literal(w, parts[5]) : r;
        r = r == LITRYN_OK ? image_href(w, im) : r;
        r = r == LITRYN_OK ? literal(w, "\"/></symbol></defs></svg>") : r;
        unit.end = w->bytes.length;
        r = r == LITRYN_OK ? litryn_vector_append(units, &unit, 1) : r;
    }
    pdf_image_index_release(w);
    return r;
}

static litryn_result emit(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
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
        paging->definitions[0] = w->bytes.length;
        TRY(append(w, (const char *)paging->retained_definitions,
                   paging->retained_definitions_length));
        paging->definitions[1] = w->bytes.length;
    }
    else
    {
        const size_t segments_before = w->work.segments;
        const size_t empty_before = w->work.empty_outlines;
        const int64_t budget_before = w->draw_budget;
        if (paging)
        {
            paging->definitions[0] = w->bytes.length;
        }
        if (!proof)
        {
            TRY(literal(w, "<svg width=\"0\" height=\"0\" aria-hidden=\"true\"><defs>"));
        }
        size_t next = first_outline;
        walk = (glyph_walk){.v = v};
        while (next < w->work.outlines && walk_next(&walk, &face, &glyph))
        {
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
            paging->definitions[1] = w->bytes.length;
            paging->definition_segments = w->work.segments - segments_before;
            paging->definition_empty = w->work.empty_outlines - empty_before;
            paging->definition_provider = budget_before - w->draw_budget;
        }
    }
    if (paging && paging->image_units)
    {
        w->image_refer = true;
        TRY(image_definitions(w, paging->image_units));
    }
    if (w->observe)
    {
        w->observe(w->observer, 2);
    }
    size_t next_graphic = 0;
    size_t next_rule = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_glyph_geometry_page *page = &v->pages[p];
        if (proof && p != w->proof_page)
        {
            while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
            {
                ++next_graphic;
            }
            while (next_rule < v->rule_count && v->rules[next_rule].page == p)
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
            const litryn_text_svg_page_retained *old =
                w->paging && w->paging->retained ? &w->paging->retained[p] : NULL;
            if (w->paging)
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
                    TRY(page_key_glyphs(v, w->order, p, w->paging, keys));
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
            TRY(literal(w, "\" data-source-page=\""));
            TRY(integer(w, v->page_boxes[p].source_page ? 1 : 0));
            TRY(literal(w, "\" data-lines=\""));
            TRY(integer(w, page->line_count));
            TRY(literal(w, "\" data-measure=\""));
            TRY(signed_integer(w, v->page_boxes[p].paper_width));
            TRY(literal(w, "\" data-extent=\""));
            TRY(signed_integer(w, v->page_boxes[p].paper_height));
            TRY(literal(w, "\" data-overfull=\""));
            TRY(integer(w, page->overfull ? 1 : 0));
            TRY(literal(w, "\""));
            TRY(spread_attributes(w, p));
            if (w->order && same && old->frames)
            {
                TRY(append(w, (const char *)old->frames, old->frames_length));
            }
            else if (w->order)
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
                w->paging->spans[2 * p] = w->bytes.length;
                if (same)
                {
                    if (!refer)
                    {
                        TRY(append(w, (const char *)old->paint, old->paint_length));
                    }
                    ++w->paging->reused_pages;
                    if (w->paging->reused)
                    {
                        w->paging->reused[p] = true;
                    }
                    w->work.glyphs += page->glyph_count;
                    while (next_rule < v->rule_count && v->rules[next_rule].page == p)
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
            TRY(literal(w,
                        "<svg class=\"page\" xmlns=\"http://www.w3.org/2000/svg\" fill=\"black\" "
                        "fill-rule=\"nonzero\" width=\""));
            TRY(number(w, (double)v->page_boxes[p].paper_width / 4294967296.0 * 96));
            TRY(literal(w, "\" height=\""));
            TRY(number(w, (double)v->page_boxes[p].paper_height / 4294967296.0 * 96));
            TRY(literal(w, "\" viewBox=\"0 0 "));
            TRY(number(w, (double)v->page_boxes[p].paper_width / 4294967296.0));
            TRY(literal(w, " "));
            TRY(number(w, (double)v->page_boxes[p].paper_height / 4294967296.0));
            TRY(literal(w, "\">"));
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
                run_end = run_bases(v, w->order, page, i, bases);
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
                TRY(rules_through(w, v, fonts, p, last, &next_rule));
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
                TRY(rules_through(w, v, fonts, p, g->line, &next_rule));
            }
        }
        if (next_rule < v->rule_count && v->rules[next_rule].page == p)
        {
            TRY(literal(w, "/Artifact BMC\n"));
            TRY(rules_through(w, v, fonts, p, SIZE_MAX, &next_rule));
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
            w->paging->spans[2 * p + 1] = w->bytes.length;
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

/* PDF 1.7 uses the native paint projection, not an SVG/HTML parser. Object
 * numbers and byte offsets are local to this export; no timestamps or source
 * strings enter the file. Forms share exact native face/glyph outlines. */
static litryn_result pdf_object(writer *w, size_t *offsets, size_t id)
{
    offsets[id] = w->bytes.length;
    TRY(integer(w, id));
    return literal(w, " 0 obj\n");
}

static litryn_result pdf_text_string(writer *w, const unsigned char *text, size_t length);

/* /PageLabels (LANGUAGE §7): a range wherever the style or prefix changes or the count does not
 * go on by one; nothing when every page is numbered 1, 2, 3, ... */
static litryn_result page_labels(writer *w, const litryn_text_svg_page_label *labels, size_t count)
{
    bool plain = true;
    for (size_t k = 0; k < count; ++k)
    {
        plain = plain && labels[k].style == 'D' && !labels[k].prefix_length &&
                labels[k].number == k + 1;
    }
    if (plain)
    {
        return LITRYN_OK;
    }
    TRY(literal(w, "/PageLabels << /Nums ["));
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_text_svg_page_label *l = labels + k;
        const litryn_text_svg_page_label *before = k ? labels + k - 1 : NULL;
        const bool numbered = l->style && l->style != 'P';
        if (before && l->style == before->style && l->style != 'P' &&
            l->prefix_length == before->prefix_length &&
            !memcmp(l->label, before->label, l->prefix_length) &&
            (!numbered || l->number == before->number + 1))
        {
            continue;
        }
        TRY(integer(w, k));
        TRY(literal(w, " << "));
        if (numbered)
        {
            const char style[] = {'/', 'S', ' ', '/', l->style, ' ', 0};
            TRY(literal(w, style));
        }
        const size_t prefix = l->style == 'P' ? l->length : l->prefix_length;
        if (prefix)
        {
            TRY(literal(w, "/P "));
            TRY(pdf_text_string(w, (const unsigned char *)l->label, prefix));
            TRY(literal(w, " "));
        }
        if (numbered && l->number != 1)
        {
            TRY(literal(w, "/St "));
            TRY(integer(w, l->number));
            TRY(literal(w, " "));
        }
        TRY(literal(w, ">> "));
    }
    return literal(w, "] >> ");
}

static litryn_result pdf_reference(writer *w, size_t id)
{
    TRY(integer(w, id));
    return literal(w, " 0 R ");
}

/* An sRGB colour space written in place: DeviceRGB, or in PDF/X-4 the ICC sRGB profile. */
static litryn_result pdf_rgb_space(writer *w)
{
    if (!w->pdfx)
    {
        return literal(w, "/DeviceRGB");
    }
    TRY(literal(w, "[/ICCBased "));
    TRY(pdf_reference(w, w->srgb_object));
    return literal(w, "]");
}

/* An image's /Interpolate: never true in PDF/X-4, which forbids it. */
static const char *pdf_interpolate(const writer *w, bool smooth)
{
    return smooth && !w->pdfx ? " /Interpolate true /Length " : " /Interpolate false /Length ";
}

static litryn_result pdf_stream_end(writer *w, size_t *offsets, size_t length_id, size_t start)
{
    const size_t count = w->bytes.length - start;
    TRY(literal(w, "\nendstream\nendobj\n"));
    TRY(pdf_object(w, offsets, length_id));
    TRY(integer(w, count));
    return literal(w, "\nendobj\n");
}

/* ---- Generated streams (OUTPUT, "PDF output size") ----
 * Each stream the writer makes itself (page contents, forms, glyph outlines, the text layer's
 * procedure and ToUnicode maps, embedded profiles, MathML) is written whole into the body, then
 * compressed by the in-tree deflate (deflate.h) and written with /FlateDecode when that is
 * smaller, as it is otherwise; image samples stream through the same compressor. What is already
 * compressed (a JPEG, a PNG's zlib stream or iCCP, a placed PDF page's streams) is never
 * recompressed. limits.uncompressed writes each generated stream as it is, and image samples in
 * stored blocks. */

static void pdf_deflater_release(writer *w)
{
    if (w->deflate)
    {
        w->temporary_bytes -= w->deflate_bytes;
        litryn_deflate_destroy(w->deflate);
        w->deflate = NULL;
        w->deflate_bytes = 0;
    }
}

/* The shared compressor for a stream of `length` bytes, charged to the storage budget: made at
 * first use for that stream, and made again, larger, between streams when one is longer than it
 * takes (what it makes does not depend on its size, deflate.h). */
static litryn_result pdf_deflater(writer *w, litryn_u64 length)
{
    const size_t longest = length < SIZE_MAX ? (size_t)length : SIZE_MAX;
    if (w->deflate && litryn_deflate_longest(w->deflate) >= longest)
    {
        return LITRYN_OK;
    }
    pdf_deflater_release(w);
    const litryn_deflate_mode mode =
        w->limits.uncompressed ? LITRYN_DEFLATE_STORE : LITRYN_DEFLATE_COMPRESS;
    const size_t bytes = litryn_deflate_bytes(mode, longest);
    if (w->temporary_bytes > w->limits.storage_bytes ||
        w->bytes.capacity > w->limits.storage_bytes - w->temporary_bytes ||
        bytes > w->limits.storage_bytes - w->temporary_bytes - w->bytes.capacity)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_deflate_create(w->bytes.allocator, mode, longest, &w->deflate));
    w->deflate_bytes = bytes;
    w->temporary_bytes += bytes;
    if (w->temporary_bytes + w->bytes.capacity > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes + w->bytes.capacity;
    }
    return LITRYN_OK;
}

/* A parked vector takes the writer's place, its capacity charged as pdf_swap_stream's is. */
static void pdf_swap_vector(writer *w, litryn_vector *parked)
{
    const litryn_vector held = w->bytes;
    w->bytes = *parked;
    *parked = held;
    w->temporary_bytes += held.capacity;
    w->temporary_bytes -= w->bytes.capacity;
}

static void pdf_streams_release(writer *w)
{
    if (w->body_open)
    {
        pdf_swap_vector(w, &w->body);
        w->body_open = false;
    }
    w->staging = false;
    w->temporary_bytes -= w->body.capacity + w->deflated.capacity;
    litryn_vector_destroy(&w->body);
    litryn_vector_destroy(&w->deflated);
    pdf_deflater_release(w);
}

/* Compressed bytes into the deflated vector, until they would be no smaller than the stream. */
typedef struct pdf_squeeze
{
    writer *w;
    size_t limit;
    bool larger;
} pdf_squeeze;

static litryn_result pdf_squeeze_sink(void *context, const unsigned char *bytes, size_t count)
{
    pdf_squeeze *q = context;
    if (count >= q->limit - q->w->bytes.length)
    {
        q->larger = true;
        return LITRYN_ERROR_LIMIT;
    }
    return append(q->w, (const char *)bytes, count);
}

/* A generated stream's data, after its dictionary's other entries: /Filter when it compresses,
 * /Length (a reference to object length_id, or written in place when length_id is zero), the
 * data, and its length object. */
static litryn_result pdf_generated(writer *w, size_t *offsets, size_t length_id,
                                   const unsigned char *data, size_t count)
{
    static const char filter[] = "/Filter /FlateDecode ";
    bool compressed = false;
    if (!w->limits.uncompressed && count > sizeof(filter) - 1)
    {
        TRY(pdf_deflater(w, count));
        w->deflated.length = 0;
        pdf_swap_vector(w, &w->deflated);
        w->staging = true;
        pdf_squeeze q = {w, count - (sizeof(filter) - 1), false};
        const litryn_result made =
            litryn_deflate_write(w->deflate, data, count, true, pdf_squeeze_sink, &q);
        w->staging = false;
        pdf_swap_vector(w, &w->deflated);
        if (made != LITRYN_OK && !q.larger)
        {
            return made;
        }
        compressed = made == LITRYN_OK;
    }
    const unsigned char *bytes = compressed ? w->deflated.data : data;
    const size_t length = compressed ? w->deflated.length : count;
    TRY(literal(w, compressed ? filter : ""));
    TRY(literal(w, "/Length "));
    if (length_id)
    {
        TRY(pdf_reference(w, length_id));
    }
    else
    {
        TRY(integer(w, length));
        TRY(literal(w, " "));
    }
    TRY(literal(w, ">>\nstream\n"));
    TRY(append(w, (const char *)bytes, length));
    TRY(literal(w, "\nendstream\nendobj\n"));
    if (length_id)
    {
        TRY(pdf_object(w, offsets, length_id));
        TRY(integer(w, length));
        TRY(literal(w, "\nendobj\n"));
    }
    return LITRYN_OK;
}

/* A generated stream's data is written into the body from here until pdf_body_end, which writes
 * it at the end of the dictionary written so far (pdf_generated). */
static litryn_result pdf_body_begin(writer *w)
{
    if (w->body_open)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->body.length = 0;
    pdf_swap_vector(w, &w->body);
    w->body_open = w->staging = true;
    return LITRYN_OK;
}

/* The generated stream set aside in w->body, for a dictionary that depends on it (a form's
 * /BBox) to be written before pdf_generated writes it. */
static litryn_result pdf_body_hold(writer *w)
{
    if (!w->body_open || w->stream_depth)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    pdf_swap_vector(w, &w->body);
    w->body_open = w->staging = false;
    return LITRYN_OK;
}

static litryn_result pdf_body_end(writer *w, size_t *offsets, size_t length_id)
{
    TRY(pdf_body_hold(w));
    return pdf_generated(w, offsets, length_id, w->body.data, w->body.length);
}

/* A form's /BBox: `box` (x0 y0 x1 y1) grown by `reach` on every side and rounded outward to whole
 * multiples of 1/grid; [0 0 0 0] for the empty box, which paints nothing. A reader clips to it in
 * device space (pdf.js does), so it stays near the form's own size at any zoom; `reach` holds
 * room past the ink, an em around a glyph and FORM_ROOM around page-space paint, so that an
 * antialiased clip edge shares no pixel with ink at any legible size and the clip changes no
 * pixel. */
static litryn_result pdf_bbox(writer *w, const double box[4], double reach, double grid)
{
    TRY(literal(w, "/BBox ["));
    if (!(box[0] <= box[2] && box[1] <= box[3]))
    {
        return literal(w, "0 0 0 0] ");
    }
    const double edges[] = {
        floor((box[0] - reach) * grid) / grid, floor((box[1] - reach) * grid) / grid,
        ceil((box[2] + reach) * grid) / grid, ceil((box[3] + reach) * grid) / grid};
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(number(w, edges[k]));
        TRY(literal(w, k < 3 ? " " : "] "));
    }
    return LITRYN_OK;
}

/* One zlib stream of a PDF image's samples (/FlateDecode), written into the output as it is
 * made by the shared compressor. */
typedef struct pdf_zstream
{
    writer *w;
    bool finished;
} pdf_zstream;

static litryn_result pdf_sink(void *context, const unsigned char *bytes, size_t count)
{
    return append(context, (const char *)bytes, count);
}

/* `length`: the stream's bytes in all. */
static litryn_result pdf_zstream_begin(writer *w, pdf_zstream *z, litryn_u64 length)
{
    *z = (pdf_zstream){w, false};
    return pdf_deflater(w, length);
}

static litryn_result pdf_zstream_write(pdf_zstream *z, const unsigned char *bytes, size_t count,
                                       bool last)
{
    const litryn_result r = litryn_deflate_write(z->w->deflate, bytes, count, last, pdf_sink, z->w);
    z->finished = last || r != LITRYN_OK;
    return r;
}

/* A stream left unfinished (its rows failed) is abandoned, so the next begins afresh. */
static void pdf_zstream_end(pdf_zstream *z)
{
    if (!z->finished && z->w->deflate)
    {
        litryn_deflate_abandon(z->w->deflate);
    }
}

/* One plane of a decoded picture as a zlib stream of filtered rows (/Predictor 15): its colour,
 * `channels` (1 or 3) of each RGBA pixel's first, or its alpha; or, with `paint`, that colour in
 * every pixel (an effect's, whose pixels are not decoded). Rows are made one at a time. */
static litryn_result pdf_plane(writer *w, const litryn_text_svg_image *im, size_t channels,
                               bool alpha, const unsigned char *paint)
{
    if (!im->width || channels > (SIZE_MAX / 4 - 4) / im->width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t length = (size_t)im->width * channels;
    if (4 * (length + 1) > w->limits.storage_bytes - w->temporary_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t held = 4 * (length + 1);
    unsigned char *rows = NULL;
    TRY(litryn_allocate(w->bytes.allocator, held, 1, (void **)&rows));
    w->temporary_bytes += held;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    unsigned char *above = rows, *row = rows + length + 1, *trial = row + length + 1,
                  *out = trial + length + 1;
    memset(above, 0, length);
    pdf_zstream z;
    litryn_result r = pdf_zstream_begin(w, &z, ((litryn_u64)length + 1) * im->height);
    for (size_t y = 0; r == LITRYN_OK && y < im->height; ++y)
    {
        const unsigned char *pixel = paint ? NULL : im->rgba + y * (size_t)im->width * 4;
        for (size_t x = 0; x < im->width; ++x)
        {
            if (paint)
            {
                memcpy(row + x * channels, paint, channels);
            }
            else if (alpha)
            {
                row[x] = pixel[x * 4 + 3];
            }
            else
            {
                memcpy(row + x * channels, pixel + x * 4, channels);
            }
        }
        litryn_png_filter_row(row, above, length, channels, trial, out);
        r = pdf_zstream_write(&z, out, length + 1, y + 1 == im->height);
        unsigned char *swap = above;
        above = row;
        row = swap;
    }
    pdf_zstream_end(&z);
    litryn_deallocate(w->bytes.allocator, rows, held, 1);
    w->temporary_bytes -= held;
    return r;
}

static litryn_result pdf_flate_parameters(writer *w, size_t colours, unsigned depth,
                                          uint32_t width);

/* A TIFF record's header, read again from its file's bytes, which its owner admitted. */
static bool tiff_record(const litryn_text_svg_image *im, litryn_tiff_header *h)
{
    return im->format == LITRYN_TEXT_SVG_TIFF && im->encoded && im->preview &&
           litryn_tiff_header_read(im->encoded, im->bytes, h) == LITRYN_OK &&
           h->width == im->width && h->height == im->height;
}

/* One plane of a TIFF's shown samples (tiff.h) as a zlib stream of filtered rows (/Predictor 15)
 * at its own depth: its colours, or its alpha. Rows come from the decoder one band at a time. */
typedef struct tiff_plane
{
    const litryn_tiff_header *h;
    bool alpha;
    size_t length, bpp;
    unsigned char *above, *row, *trial, *out;
    pdf_zstream z;
} tiff_plane;

static litryn_result tiff_plane_row(void *user, uint32_t y, const unsigned char *samples)
{
    tiff_plane *p = user;
    const size_t size = p->h->depth / 8;
    const size_t shown = p->h->colours + p->h->alpha;
    if (!p->alpha && !p->h->alpha)
    {
        memcpy(p->row, samples, p->length);
    }
    else
    {
        for (size_t x = 0; x < p->h->width; ++x)
        {
            const unsigned char *pixel = samples + x * shown * size;
            if (p->alpha)
            {
                memcpy(p->row + x * size, pixel + p->h->colours * size, size);
            }
            else
            {
                memcpy(p->row + x * p->bpp, pixel, p->bpp);
            }
        }
    }
    litryn_png_filter_row(p->row, p->above, p->length, p->bpp, p->trial, p->out);
    unsigned char *swap = p->above;
    p->above = p->row;
    p->row = swap;
    return pdf_zstream_write(&p->z, p->out, p->length + 1, y + 1 == p->h->height);
}

static litryn_result pdf_tiff_plane(writer *w, const litryn_text_svg_image *im,
                                    const litryn_tiff_header *h, bool alpha)
{
    const size_t size = h->depth / 8;
    const size_t channels = alpha ? 1 : h->colours;
    if (channels * size > (SIZE_MAX / 4 - 4) / h->width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    tiff_plane p = {.h = h, .alpha = alpha, .bpp = channels * size};
    p.length = (size_t)h->width * p.bpp;
    const size_t held = 4 * (p.length + 1);
    if (held > w->limits.storage_bytes - w->temporary_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    unsigned char *rows = NULL;
    TRY(litryn_allocate(w->bytes.allocator, held, 1, (void **)&rows));
    w->temporary_bytes += held;
    p.above = rows;
    p.row = rows + p.length + 1;
    p.trial = p.row + p.length + 1;
    p.out = p.trial + p.length + 1;
    memset(p.above, 0, p.length);
    litryn_result r = pdf_zstream_begin(w, &p.z, ((litryn_u64)p.length + 1) * h->height);
    size_t peak = 0;
    if (r == LITRYN_OK)
    {
        r = litryn_tiff_decode(w->bytes.allocator, im->encoded, im->bytes, h,
                               w->limits.storage_bytes - w->temporary_bytes, tiff_plane_row, &p,
                               &peak, NULL);
    }
    if (w->temporary_bytes + peak > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes + peak;
    }
    pdf_zstream_end(&p.z);
    litryn_deallocate(w->bytes.allocator, rows, held, 1);
    w->temporary_bytes -= held;
    return r;
}

/* A TIFF's image at object `id`, its length at id + 1 and, with alpha that is not everywhere
 * full, its soft mask at id + 2 and that one's length at id + 3: its shown samples at their own
 * depth (8 or 16 bits), grey, RGB or CMYK (DeviceCMYK, so a press file's inks stay its inks), or
 * in its ICC profile's space (object `profile`). */
static litryn_result pdf_tiff(writer *w, size_t *offsets, size_t id,
                              const litryn_text_svg_image *im, size_t profile)
{
    litryn_tiff_header h;
    if (!tiff_record(im, &h))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool masked = h.alpha && !im->opaque;
    static const char *const spaces[] = {"", "/DeviceGray", "", "", "/DeviceCMYK"};
    for (size_t plane = 0; plane < (masked ? 2u : 1u); ++plane)
    {
        const size_t at = id + 2 * plane;
        TRY(pdf_object(w, offsets, at));
        TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
        TRY(integer(w, im->width));
        TRY(literal(w, " /Height "));
        TRY(integer(w, im->height));
        TRY(literal(w, " /ColorSpace "));
        if (plane)
        {
            TRY(literal(w, "/DeviceGray"));
        }
        else if (im->colour.space == LITRYN_IMAGE_ICC)
        {
            TRY(literal(w, "[/ICCBased "));
            TRY(pdf_reference(w, profile));
            TRY(literal(w, "]"));
        }
        else
        {
            TRY(h.colours == 3 ? pdf_rgb_space(w) : literal(w, spaces[h.colours]));
        }
        TRY(literal(w, " /BitsPerComponent "));
        TRY(integer(w, h.depth));
        TRY(pdf_flate_parameters(w, plane ? 1 : h.colours, h.depth, im->width));
        TRY(literal(w, " /Interpolate false /Length "));
        TRY(pdf_reference(w, at + 1));
        if (!plane && masked)
        {
            TRY(literal(w, "/SMask "));
            TRY(pdf_reference(w, id + 2));
        }
        TRY(literal(w, ">>\nstream\n"));
        const size_t start = w->bytes.length;
        TRY(pdf_tiff_plane(w, im, &h, plane == 1));
        TRY(pdf_stream_end(w, offsets, at + 1, start));
    }
    for (size_t k = masked ? 4 : 2; k < 4; ++k)
    {
        TRY(pdf_object(w, offsets, id + k));
        TRY(literal(w, "null\nendobj\n"));
    }
    return LITRYN_OK;
}

/* A PNG record whose rows PDF can show as they are stored (litryn_png_look's direct): a file's
 * own, never an effect's raster, which smooths. *look is what the PNG says, zero-filled (depth
 * zero) when it does not read. */
static bool png_direct(const litryn_text_svg_image *im, litryn_png_look *look)
{
    *look = (litryn_png_look){0};
    if (im->format != LITRYN_TEXT_SVG_PNG ||
        litryn_png_look_read(im->encoded, im->bytes, look) != LITRYN_OK)
    {
        *look = (litryn_png_look){0};
        return false;
    }
    return look->direct && !im->interpolate;
}

bool litryn_text_svg_image_direct(const litryn_text_svg_image *image)
{
    litryn_png_look look;
    return image && image->encoded && png_direct(image, &look);
}

/* A zlib stream of rows filtered by PNG's predictors, each row's own (/Predictor 15). */
static litryn_result pdf_flate_parameters(writer *w, size_t colours, unsigned depth, uint32_t width)
{
    TRY(literal(w, " /Filter /FlateDecode /DecodeParms << /Predictor 15 /Colors "));
    TRY(integer(w, colours));
    TRY(literal(w, " /BitsPerComponent "));
    TRY(integer(w, depth));
    TRY(literal(w, " /Columns "));
    TRY(integer(w, width));
    return literal(w, " >>");
}

static litryn_result pdf_calibrated(writer *w, const litryn_image_colour *colour);

/* A PNG's colour space, before any palette: device grey or RGB, its ICC profile's object
 * `profile`, or its calibrated space. */
static litryn_result pdf_image_space(writer *w, const litryn_image_colour *colour, bool grey,
                                     size_t profile)
{
    if (colour->space == LITRYN_IMAGE_ICC)
    {
        TRY(literal(w, "[/ICCBased "));
        TRY(pdf_reference(w, profile));
        return literal(w, "]");
    }
    if (colour->space == LITRYN_IMAGE_CALIBRATED)
    {
        return pdf_calibrated(w, colour);
    }
    return grey ? literal(w, "/DeviceGray") : pdf_rgb_space(w);
}

/* An image's embedded ICC profile as a stream at object `id`, its length at id + 1: a JPEG's APP2
 * parts joined and a TIFF's tag, generated streams; a PNG's iCCP zlib stream as it is
 * (/FlateDecode); N its samples' components. */
static litryn_result pdf_image_profile(writer *w, size_t *offsets, size_t id,
                                       const litryn_text_svg_image *im)
{
    TRY(pdf_object(w, offsets, id));
    TRY(literal(w, "<< /N "));
    TRY(integer(w, im->colour.components));
    if (im->colour.deflated || im->format == LITRYN_TEXT_SVG_TIFF)
    {
        if (im->colour.offset > im->bytes || im->colour.length > im->bytes - im->colour.offset)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (!im->colour.deflated)
        {
            TRY(literal(w, " "));
            return pdf_generated(w, offsets, id + 1, im->encoded + im->colour.offset,
                                 im->colour.length);
        }
        TRY(literal(w, " /Filter /FlateDecode /Length "));
        TRY(pdf_reference(w, id + 1));
        TRY(literal(w, ">>\nstream\n"));
        const size_t start = w->bytes.length;
        TRY(append(w, (const char *)im->encoded + im->colour.offset, im->colour.length));
        return pdf_stream_end(w, offsets, id + 1, start);
    }
    /* The parts joined, through the size the profile's header states (a part's padding after it
     * is not the profile's). */
    litryn_icc_parts parts;
    TRY(litryn_jpeg_profile_parts(im->encoded, im->bytes, &parts));
    TRY(literal(w, " "));
    TRY(pdf_body_begin(w));
    size_t left = im->colour.profile_bytes;
    for (unsigned k = 0; k < parts.count && left; ++k)
    {
        const size_t take = parts.lengths[k] < left ? parts.lengths[k] : left;
        TRY(append(w, (const char *)parts.bytes[k], take));
        left -= take;
    }
    if (left)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return pdf_body_end(w, offsets, id + 1);
}

/* A PNG's gAMA (and cHRM) as a /CalGray or /CalRGB space: its white point, its decoding exponent
 * and, for colour, its primaries' matrix (image_colour.h). */
static litryn_result pdf_calibrated(writer *w, const litryn_image_colour *colour)
{
    const bool grey = colour->components == 1;
    TRY(literal(w, grey ? "[/CalGray << /WhitePoint [" : "[/CalRGB << /WhitePoint ["));
    TRY(pdf_numbers(w, colour->white, 3));
    TRY(literal(w, "] /Gamma "));
    if (grey)
    {
        TRY(pdf_numbers(w, &colour->gamma, 1));
    }
    else
    {
        const double gamma[3] = {colour->gamma, colour->gamma, colour->gamma};
        TRY(literal(w, "["));
        TRY(pdf_numbers(w, gamma, 3));
        TRY(literal(w, "] /Matrix ["));
        TRY(pdf_numbers(w, colour->matrix, 9));
        TRY(literal(w, "]"));
    }
    return literal(w, ">>]");
}

/* EXIF's orientations as maps of PDF's image space (u right, v up, the stored first row at the
 * top) onto the picture as shown: X = a u + c v + e, Y = b u + d v + f. */
static const signed char pdf_orientation_map[9][6] = {
    {1, 0, 0, 1, 0, 0},   {1, 0, 0, 1, 0, 0},  {-1, 0, 0, 1, 1, 0},
    {-1, 0, 0, -1, 1, 1}, {1, 0, 0, -1, 0, 1}, {0, -1, -1, 0, 1, 1},
    {0, -1, 1, 0, 0, 1},  {0, 1, 1, 0, 0, 0},  {0, 1, -1, 0, 1, 0}};

/* An image's placing matrix [sx 0 0 sy x y] made to show its pixels turned by orientation `o`
 * (2 to 8): the orientation's map, then the placing. */
static litryn_result pdf_orient(double matrix[6], unsigned o)
{
    if (o > 8 || matrix[1] != 0 || matrix[2] != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const signed char *m = pdf_orientation_map[o];
    const double sx = matrix[0], sy = matrix[3], x = matrix[4], y = matrix[5];
    /* Zeros stay positive zeros, whose spelling has no sign. */
    matrix[0] = m[0] ? m[0] * sx : 0.0;
    matrix[1] = m[1] ? m[1] * sy : 0.0;
    matrix[2] = m[2] ? m[2] * sx : 0.0;
    matrix[3] = m[3] ? m[3] * sy : 0.0;
    matrix[4] = m[4] ? m[4] * sx + x : x;
    matrix[5] = m[5] ? m[5] * sy + y : y;
    return LITRYN_OK;
}

static litryn_result pdf_numbers(writer *w, const double *values, size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        TRY(number(w, values[i]));
        TRY(literal(w, " "));
    }
    return LITRYN_OK;
}

/* A path's points, x y pairs, each widening a form's gathered box (bound). */
static litryn_result pdf_points(writer *w, const double *values, size_t count)
{
    for (size_t i = 0; i + 1 < count; i += 2)
    {
        bound(w, values[i], values[i + 1]);
    }
    return pdf_numbers(w, values, count);
}

static litryn_result pdf_path(writer *w, const litryn_path_segment *path, size_t count, int64_t dx,
                              int64_t dy)
{
    double x = 0;
    double y = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_path_segment *s = &path[i];
        double xs[3];
        double ys[3];
        for (size_t k = 0; k < 3; ++k)
        {
            xs[k] = (double)(s->x[k] + dx) / 4294967296.0;
            ys[k] = (double)(s->y[k] + dy) / 4294967296.0;
        }
        switch (s->verb)
        {
            case LITRYN_PATH_MOVE:
            case LITRYN_PATH_LINE:
            {
                const double point[] = {xs[0], ys[0]};
                TRY(pdf_points(w, point, 2));
                TRY(literal(w, s->verb == LITRYN_PATH_MOVE ? "m " : "l "));
                x = xs[0];
                y = ys[0];
                break;
            }
            case LITRYN_PATH_QUAD:
            {
                /* PDF has only cubics; degree elevation of the same curve. */
                const double curve[] = {x + 2.0 / 3.0 * (xs[0] - x),
                                        y + 2.0 / 3.0 * (ys[0] - y),
                                        xs[1] + 2.0 / 3.0 * (xs[0] - xs[1]),
                                        ys[1] + 2.0 / 3.0 * (ys[0] - ys[1]),
                                        xs[1],
                                        ys[1]};
                TRY(pdf_points(w, curve, 6));
                TRY(literal(w, "c "));
                x = xs[1];
                y = ys[1];
                break;
            }
            case LITRYN_PATH_CUBIC:
            {
                const double curve[] = {xs[0], ys[0], xs[1], ys[1], xs[2], ys[2]};
                TRY(pdf_points(w, curve, 6));
                TRY(literal(w, "c "));
                x = xs[2];
                y = ys[2];
                break;
            }
            case LITRYN_PATH_CLOSE:
                TRY(literal(w, "h "));
                break;
        }
    }
    return LITRYN_OK;
}

/* The form's vector takes the writer's place; a swap keeps both vectors whole. Whichever is
 * parked stays charged to the storage budget, since append() only sees the current one. */
static void pdf_swap_stream(writer *w, size_t form)
{
    const litryn_vector held = w->bytes;
    w->bytes = w->forms[form];
    w->forms[form] = held;
    w->temporary_bytes += held.capacity;
    w->temporary_bytes -= w->bytes.capacity;
}

/* Which output stream is being written: the page's, or a transparency group's. */
static litryn_result pdf_push_form(writer *w, size_t form)
{
    if (w->stream_depth == sizeof(w->stream_stack) / sizeof(w->stream_stack[0]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    pdf_swap_stream(w, form);
    w->stream_stack[w->stream_depth++] = form;
    return LITRYN_OK;
}

static void pdf_pop_form(writer *w)
{
    pdf_swap_stream(w, w->stream_stack[--w->stream_depth]);
}

/* One scope's map and clip on the graphics state; the same for what paints and for its text. */
static litryn_result pdf_scope_state(writer *w, const litryn_text_svg_scope *scope)
{
    if (!litryn_affine_is_identity(&scope->matrix))
    {
        const double m[] = {
            (double)scope->matrix.a / 4294967296.0, (double)scope->matrix.b / 4294967296.0,
            (double)scope->matrix.c / 4294967296.0, (double)scope->matrix.d / 4294967296.0,
            (double)scope->matrix.e / 4294967296.0, (double)scope->matrix.f / 4294967296.0};
        TRY(pdf_numbers(w, m, 6));
        TRY(literal(w, "cm\n"));
    }
    if (scope->clipped)
    {
        if (scope->clip_count)
        {
            TRY(pdf_path(w, scope->clip, scope->clip_count, 0, 0));
            TRY(literal(w, scope->clip_even_odd ? "W* n\n" : "W n\n"));
        }
        else
        {
            /* An empty clip region clips everything. */
            TRY(literal(w, "0 0 0 0 re W n\n"));
        }
    }
    return LITRYN_OK;
}

static litryn_result pdf_open(writer *w, const litryn_text_svg_graphic *g)
{
    const litryn_text_svg_scope *scope = &g->scope;
    TRY(literal(w, "q\n"));
    TRY(pdf_scope_state(w, scope));
    const bool effect = scope_group(scope);
    if (w->effect_depth == sizeof(w->effect_stack) / sizeof(w->effect_stack[0]))
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->effect_stack[w->effect_depth++] = effect;
    if (!effect)
    {
        return LITRYN_OK;
    }
    const size_t form = w->next_form++;
    TRY(literal(w, "/gs"));
    TRY(integer(w, w->next_state++));
    TRY(literal(w, " gs /f"));
    TRY(integer(w, form));
    TRY(literal(w, " Do\n"));
    return pdf_push_form(w, form);
}

static litryn_result pdf_operation(writer *w, const litryn_text_svg_graphic *g, size_t index);

static size_t pdf_mark_of(const writer *w, size_t tag);

static size_t pdf_span_at(const writer *w, size_t display, size_t logical);

static bool pdf_scope_hidden(const writer *w, size_t scope);

/* An element whose own content is text: a Figure inside one is an object in its line, read
 * among its text by its key. */
static bool pdf_text_role(litryn_text_svg_role role)
{
    return role == LITRYN_TEXT_SVG_ROLE_P || role == LITRYN_TEXT_SVG_ROLE_H ||
           role == LITRYN_TEXT_SVG_ROLE_CAPTION || role == LITRYN_TEXT_SVG_ROLE_CODE ||
           role == LITRYN_TEXT_SVG_ROLE_LINK || role == LITRYN_TEXT_SVG_ROLE_SPAN ||
           role == LITRYN_TEXT_SVG_ROLE_LBL;
}

static const char *const pdf_roles[] = {
    "P",       "H",    "L",    "LI",         "Lbl",     "LBody", "Figure",
    "Caption", "Code", "Link", "BlockQuote", "Table",   "THead", "TBody",
    "TFoot",   "TR",   "TH",   "TD",         "Formula", "Span",  "Note"};
_Static_assert(sizeof(pdf_roles) / sizeof(pdf_roles[0]) == LITRYN_TEXT_SVG_ROLE_COUNT,
               "a PDF structure type for every role");

/* Open a marked-content sequence that belongs to an element and record it, in whichever stream the
 * writer is in: a transparency form has its own MCIDs and its own /StructParents. */
static litryn_result pdf_mark_content(writer *w, size_t tag, size_t key)
{
    const litryn_text_svg_tag *t = &w->structure->tags[tag];
    const size_t form = w->stream_depth ? w->stream_stack[w->stream_depth - 1] : SIZE_MAX;
    const size_t mcid = form == SIZE_MAX ? w->page_mcid++ : w->form_mcids[form]++;
    const size_t at = w->item_count++;
    w->items[at] = (pdf_item){tag, key, w->current_page, mcid, form, SIZE_MAX, SIZE_MAX};
    if (w->tag_last[tag] == SIZE_MAX)
    {
        w->tag_first[tag] = at;
    }
    else
    {
        w->items[w->tag_last[tag]].next_of_tag = at;
    }
    w->tag_last[tag] = at;
    if (form != SIZE_MAX)
    {
        if (w->form_last[form] == SIZE_MAX)
        {
            w->form_first[form] = at;
        }
        else
        {
            w->items[w->form_last[form]].next_of_form = at;
        }
        w->form_last[form] = at;
    }
    TRY(literal(w, "/"));
    TRY(literal(w, pdf_roles[t->role]));
    if (t->role == LITRYN_TEXT_SVG_ROLE_H)
    {
        TRY(integer(w, t->level));
    }
    TRY(literal(w, " << /MCID "));
    TRY(integer(w, mcid));
    return literal(w, " >> BDC\n");
}

/* Fill the current path with graphic `index`'s shading, `/shN` in the shared resources. */
static litryn_result pdf_shading_map(writer *w, const litryn_text_svg_graphic *g,
                                     const char *before, const char *after);

static litryn_result pdf_shade(writer *w, const litryn_text_svg_graphic *g, size_t index,
                               bool even_odd)
{
    TRY(literal(w, even_odd ? "W* n " : "W n "));
    TRY(pdf_shading_map(w, g, "", "cm "));
    TRY(literal(w, "/sh"));
    TRY(integer(w, index));
    return literal(w, " sh\n");
}

/* A gradient's colour function over [0, 1]: its stops' segments, the colour held before the
 * first stop and after the last, a segment of no width left out; one segment is a FunctionType 2,
 * more a FunctionType 3 stitching them. */
/* Point `i` of a gradient's colour function (pdf_gradient_function): its stops, the first held
 * from 0 when it starts later (`lead`) and the last held to 1 when it ends sooner; *at where. */
static const litryn_gradient_stop *function_stop(const litryn_text_svg_gradient *g, bool lead,
                                                 size_t i, double *at)
{
    if (lead && i == 0)
    {
        *at = 0;
        return &g->stops[0];
    }
    i -= lead;
    if (i == g->count)
    {
        *at = 1;
        return &g->stops[g->count - 1];
    }
    *at = gradient_at(g, i);
    return &g->stops[i];
}

static litryn_result pdf_gradient_function(writer *w, const litryn_text_svg_gradient *gradient)
{
    const bool lead = gradient_at(gradient, 0) > 0;
    const size_t count = gradient->count + lead + (gradient_at(gradient, gradient->count - 1) < 1);
    size_t segments = 0;
    double before = 0;
    double at = 0;
    (void)function_stop(gradient, lead, 0, &before);
    for (size_t i = 1; i < count; ++i, before = at)
    {
        (void)function_stop(gradient, lead, i, &at);
        segments += at > before;
    }
    if (segments > 1)
    {
        TRY(literal(w, "<< /FunctionType 3 /Domain [0 1] /Functions ["));
    }
    for (size_t i = 1; i < count; ++i)
    {
        const litryn_gradient_stop *a = function_stop(gradient, lead, i - 1, &before);
        const litryn_gradient_stop *b = function_stop(gradient, lead, i, &at);
        if (!(at > before))
        {
            continue;
        }
        const double from[] = {stop_channel(a, 0) / 255.0, stop_channel(a, 1) / 255.0,
                               stop_channel(a, 2) / 255.0};
        const double to[] = {stop_channel(b, 0) / 255.0, stop_channel(b, 1) / 255.0,
                             stop_channel(b, 2) / 255.0};
        TRY(literal(w, "<< /FunctionType 2 /Domain [0 1] /C0 ["));
        TRY(b->ink.space ? ink_components(w, &a->ink) : pdf_numbers(w, from, 3));
        TRY(literal(w, "] /C1 ["));
        TRY(b->ink.space ? ink_components(w, &b->ink) : pdf_numbers(w, to, 3));
        TRY(literal(w, "] /N 1 >> "));
    }
    if (segments > 1)
    {
        TRY(literal(w, "] /Bounds ["));
        size_t seen = 0;
        for (size_t i = 1; i < count; ++i)
        {
            (void)function_stop(gradient, lead, i - 1, &before);
            (void)function_stop(gradient, lead, i, &at);
            if (at > before && ++seen < segments)
            {
                TRY(number(w, at));
                TRY(literal(w, " "));
            }
        }
        TRY(literal(w, "] /Encode ["));
        for (size_t i = 0; i < segments; ++i)
        {
            TRY(literal(w, "0 1 "));
        }
        TRY(literal(w, "] >>"));
    }
    return LITRYN_OK;
}

static litryn_result pdf_color_space(writer *w, const litryn_ink *ink);

/* Whether a graphic's shading is an ellipse: a radial one written about the unit circle, which
 * the map (pdf_shading_map) takes onto it, since a radial shading's circles stay circles. */
static bool pdf_elliptic(const litryn_text_svg_graphic *g)
{
    double geometry[6];
    gradient_geometry(g, geometry);
    return g->gradient.radial && !radial_round(geometry);
}

/* An elliptic shading's map between `before` and `after` (`cm`, or a pattern's /Matrix), nothing
 * for any other. */
static litryn_result pdf_shading_map(writer *w, const litryn_text_svg_graphic *g,
                                     const char *before, const char *after)
{
    if (!pdf_elliptic(g))
    {
        return LITRYN_OK;
    }
    double geometry[6];
    gradient_geometry(g, geometry);
    const double map[6] = {geometry[2], geometry[3], geometry[4],
                           geometry[5], geometry[0], geometry[1]};
    TRY(literal(w, before));
    TRY(pdf_numbers(w, map, 6));
    return literal(w, after);
}

/* A graphic's shading dictionary, in the page's inches: axial along its angle, or radial from its
 * centre, extended past both ends; an ellipse about the unit circle, mapped where it paints. */
static litryn_result pdf_shading_dictionary(writer *w, const litryn_text_svg_graphic *g)
{
    double geometry[6];
    gradient_geometry(g, geometry);
    TRY(literal(w, g->gradient.radial ? "<< /ShadingType 3 /ColorSpace "
                                      : "<< /ShadingType 2 /ColorSpace "));
    TRY(pdf_color_space(w, &g->gradient.stops[0].ink));
    TRY(literal(w, " /Coords ["));
    if (g->gradient.radial && !radial_round(geometry))
    {
        static const double unit[] = {0, 0, 0, 0, 0, 1};
        TRY(pdf_numbers(w, unit, 6));
    }
    else if (g->gradient.radial)
    {
        const double coords[] = {geometry[0], geometry[1], 0,
                                 geometry[0], geometry[1], geometry[2]};
        TRY(pdf_numbers(w, coords, 6));
    }
    else
    {
        TRY(pdf_numbers(w, geometry, 4));
    }
    TRY(literal(w, "] /Extend [true true] /Function "));
    TRY(pdf_gradient_function(w, &g->gradient));
    return literal(w, " >> ");
}

/* Graphic `index`'s shading, named by it. */
static litryn_result pdf_shading(writer *w, const litryn_text_svg_graphic *g, size_t index)
{
    TRY(literal(w, "/sh"));
    TRY(integer(w, index));
    TRY(literal(w, " "));
    return pdf_shading_dictionary(w, g);
}

/* Whether a record strokes in a gradient (LANGUAGE §5): a line's, or an outline's stroke. */
static bool gradient_stroke(const litryn_text_svg_graphic *g)
{
    return g->op == LITRYN_TEXT_SVG_PAINT && g->gradient.count && (g->line || g->outlined) &&
           !g->image.encoded;
}

static litryn_result pdf_stroke(writer *w, const litryn_text_svg_graphic *g, bool outline);

/* How far a stroke's paint reaches past its path (pdf_stroke): half its width, times the miter
 * limit where an outline's joins are mitred and the square root of two at a square cap's
 * corners; no dash reaches farther. */
static double stroke_reach(const litryn_text_svg_graphic *g)
{
    const double half = (double)(g->align ? 2 * g->stroke : g->stroke) / 4294967296.0 / 2;
    double times = g->cap == 2 ? sqrt(2.0) : 1;
    if (!g->line && !g->join)
    {
        const double limit = g->miter ? (double)g->miter / 4294967296.0 : 4;
        times = limit > times ? limit : times;
    }
    return half * times;
}

/* A gradient stroke's form, object `id` and its length `id + 1`: its stroke painted in a shading
 * pattern, its box the path's control box widened by the stroke's reach and FORM_ROOM
 * (pdf_bbox). A pattern's space is its content stream's, and a form's is the user space where it
 * is drawn, so the pattern paints the stroke exactly where a fill's shading would paint that box,
 * inside any scope, group or mask. */
static litryn_result pdf_stroke_form(writer *w, size_t *offsets, size_t id,
                                     const litryn_text_svg_graphic *g)
{
    TRY(pdf_body_begin(w));
    TRY(literal(w, "/Pattern CS /p SCN\n"));
    bound_begin(w);
    litryn_result drawn = LITRYN_OK;
    if (g->line)
    {
        const double ends[] = {(double)g->left / 4294967296.0, (double)g->top / 4294967296.0,
                               (double)g->right / 4294967296.0, (double)g->bottom / 4294967296.0};
        drawn = pdf_points(w, ends, 2);
        drawn = drawn == LITRYN_OK ? literal(w, "m ") : drawn;
        drawn = drawn == LITRYN_OK ? pdf_points(w, ends + 2, 2) : drawn;
        drawn = drawn == LITRYN_OK ? literal(w, "l ") : drawn;
    }
    else
    {
        drawn = pdf_path(w, g->path ? g->path : g->outline,
                         g->path ? g->path_count : g->outline_count, g->left, g->top);
    }
    w->bounding = false;
    TRY(drawn);
    TRY(pdf_stroke(w, g, !g->line));
    TRY(pdf_body_hold(w));
    TRY(pdf_object(w, offsets, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Form /FormType 1 "));
    TRY(pdf_bbox(w, w->bounds, stroke_reach(g) + FORM_ROOM, 1000));
    TRY(literal(w, "/Resources << /Pattern << /p << /PatternType 2 "));
    TRY(pdf_shading_map(w, g, "/Matrix [", "] "));
    TRY(literal(w, "/Shading "));
    TRY(pdf_shading_dictionary(w, g));
    TRY(literal(w, ">> >> >> "));
    TRY(pdf_generated(w, offsets, id + 1, w->body.data, w->body.length));
    for (size_t k = 2; k < 4; ++k)
    {
        TRY(pdf_object(w, offsets, id + k));
        TRY(literal(w, "null\nendobj\n"));
    }
    return LITRYN_OK;
}

/* Draws graphic `index`'s gradient stroke, its form. */
static litryn_result pdf_stroke_do(writer *w, size_t index)
{
    TRY(literal(w, "/s"));
    TRY(integer(w, index));
    return literal(w, " Do\n");
}

/* A stroke's width and line, then S (LANGUAGE §5): caps and joins as written (butt and mitred
 * unless written), an outline's miter limit SVG's 4, and its dashes; an aligned stroke twice as
 * wide. */
static litryn_result pdf_stroke(writer *w, const litryn_text_svg_graphic *g, bool outline)
{
    TRY(number(w, (double)(g->align ? 2 * g->stroke : g->stroke) / 4294967296.0));
    TRY(literal(w, " w "));
    TRY(integer(w, g->cap));
    TRY(literal(w, " J "));
    TRY(integer(w, g->join));
    if (g->miter)
    {
        TRY(literal(w, " j "));
        TRY(number(w, (double)g->miter / 4294967296.0));
        TRY(literal(w, " M"));
    }
    else
    {
        TRY(literal(w, outline ? " j 4 M" : " j"));
    }
    if (g->dash_count)
    {
        TRY(literal(w, " ["));
        for (size_t i = 0; i < g->dash_count; ++i)
        {
            TRY(literal(w, i ? " " : ""));
            TRY(number(w, (double)g->dash[i] / 4294967296.0));
        }
        TRY(literal(w, "] 0 d"));
    }
    return literal(w, " S\n");
}

static litryn_result pdf_name(writer *w, const char *name);

/* CMYK's space: DeviceCMYK, the document's profile being its output intent. */
static litryn_result pdf_cmyk_space(writer *w)
{
    return literal(w, "/DeviceCMYK");
}

/* A separation for one ink (/All for registration): its tint over [0, 1] runs linearly from no
 * ink to its CMYK, exactly, a FunctionType 2 into the CMYK space. */
static litryn_result pdf_separation(writer *w, const char *name, const litryn_u16 cmyk[4])
{
    TRY(literal(w, "[/Separation "));
    TRY(pdf_name(w, name ? name : "All"));
    TRY(literal(w, " "));
    TRY(pdf_cmyk_space(w));
    TRY(literal(w, " << /FunctionType 2 /Domain [0 1] /C0 [0 0 0 0] /C1 ["));
    const litryn_ink fallback = {.space = LITRYN_INK_CMYK,
                                 .value = {cmyk[0], cmyk[1], cmyk[2], cmyk[3]}};
    TRY(ink_components(w, &fallback));
    return literal(w, "] /N 1 >>]");
}

static const litryn_u16 registration_cmyk[4] = {LITRYN_INK_ONE, LITRYN_INK_ONE, LITRYN_INK_ONE,
                                                LITRYN_INK_ONE};

/* An ink's colour space written in place, as a shading names it. */
static litryn_result pdf_color_space(writer *w, const litryn_ink *ink)
{
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            return literal(w, "/DeviceGray");
        case LITRYN_INK_CMYK:
            return pdf_cmyk_space(w);
        case LITRYN_INK_LAB:
            return literal(w, "[/Lab << /WhitePoint [.9642 1 .8249] /Range [-128 127 -128 127] "
                              ">>]");
        case LITRYN_INK_SPOT:
            if (!w->inks || ink->spot >= w->inks->spot_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            return pdf_separation(w, w->inks->spots[ink->spot].name,
                                  w->inks->spots[ink->spot].fallback);
        case LITRYN_INK_REGISTRATION:
            return pdf_separation(w, NULL, registration_cmyk);
        default:
            return pdf_rgb_space(w);
    }
}

/* The named colour spaces paint selects with cs (LANGUAGE §5): each spot ink, registration,
 * Lab and the profile's CMYK, those the document has. */
static litryn_result pdf_color_spaces(writer *w)
{
    const size_t spots = w->inks ? w->inks->spot_count : 0;
    if (!spots && !w->registration && !w->lab && !w->pdfx)
    {
        return LITRYN_OK;
    }
    TRY(literal(w, "/ColorSpace << "));
    if (w->pdfx)
    {
        TRY(literal(w, "/srgb "));
        TRY(pdf_rgb_space(w));
        TRY(literal(w, " "));
    }
    for (size_t i = 0; i < spots; ++i)
    {
        TRY(literal(w, "/sp"));
        TRY(integer(w, i));
        TRY(literal(w, " "));
        TRY(pdf_color_space(w,
                            &(const litryn_ink){.space = LITRYN_INK_SPOT, .spot = (litryn_u32)i}));
        TRY(literal(w, " "));
    }
    if (w->registration)
    {
        TRY(literal(w, "/all "));
        TRY(pdf_separation(w, NULL, registration_cmyk));
        TRY(literal(w, " "));
    }
    if (w->lab)
    {
        TRY(literal(w, "/lab "));
        TRY(pdf_color_space(w, &(const litryn_ink){.space = LITRYN_INK_LAB}));
        TRY(literal(w, " "));
    }
    return literal(w, ">> ");
}

/* What the PDF's paint uses of print colour: overprinting, Lab and registration, read from every
 * paint record, text style and rule before any is written. */
static litryn_result pdf_ink_use(writer *w, const litryn_text_display_view *v)
{
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_graphic *g = &w->graphics[i];
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            continue;
        }
        w->overprints = w->overprints || g->overprint;
        for (size_t k = 0; k <= g->gradient.count; ++k)
        {
            const litryn_ink *ink = k ? &g->gradient.stops[k - 1].ink : &g->ink;
            w->lab = w->lab || ink->space == LITRYN_INK_LAB;
            w->registration = w->registration || ink->space == LITRYN_INK_REGISTRATION;
        }
    }
    for (size_t i = 0; i < v->rule_count; ++i)
    {
        w->lab = w->lab || v->rules[i].ink.space == LITRYN_INK_LAB;
        w->registration = w->registration || v->rules[i].ink.space == LITRYN_INK_REGISTRATION;
    }
    size_t page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, i, 1);
        const litryn_text_draw d = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw_style *st = &r->styles[d.style - r->first_style];
        w->overprints = w->overprints || text_overprints(st->color, &st->ink);
        w->lab = w->lab || st->ink.space == LITRYN_INK_LAB;
        w->registration = w->registration || st->ink.space == LITRYN_INK_REGISTRATION;
        if (st->stroke_width)
        {
            w->overprints = w->overprints || text_overprints(st->stroke_color, &st->stroke_ink);
            w->lab = w->lab || st->stroke_ink.space == LITRYN_INK_LAB;
            w->registration = w->registration || st->stroke_ink.space == LITRYN_INK_REGISTRATION;
        }
        if (st->gradient)
        {
            /* Each shade its text fills with, named by first use before the pages name it. */
            size_t k = 0;
            TRY(text_shade_find(w, v, st->gradient, d.geometry.line, &k));
            for (size_t stop = 0; stop < w->text_shades[k].g.gradient.count; ++stop)
            {
                const litryn_ink *ink = &w->text_shades[k].g.gradient.stops[stop].ink;
                w->lab = w->lab || ink->space == LITRYN_INK_LAB;
                w->registration = w->registration || ink->space == LITRYN_INK_REGISTRATION;
            }
        }
    }
    for (size_t i = 0; i < v->rule_count; ++i)
    {
        if (v->rules[i].gradient)
        {
            /* A text line's shade, after every glyph's. */
            size_t k = 0;
            TRY(text_shade_find(w, v, v->rules[i].gradient, v->rules[i].line, &k));
            for (size_t stop = 0; stop < w->text_shades[k].g.gradient.count; ++stop)
            {
                const litryn_ink *ink = &w->text_shades[k].g.gradient.stops[stop].ink;
                w->lab = w->lab || ink->space == LITRYN_INK_LAB;
                w->registration = w->registration || ink->space == LITRYN_INK_REGISTRATION;
            }
        }
    }
    return LITRYN_OK;
}

/* The placed page graphic `index` is, or SIZE_MAX. */
static size_t placed_index(const writer *w, size_t index)
{
    for (size_t k = 0; k < w->placed_count; ++k)
    {
        if (w->placed_graphic[k] == index)
        {
            return k;
        }
    }
    return SIZE_MAX;
}

static litryn_result pdf_graphic(writer *w, const litryn_text_svg_graphic *g, size_t index)
{
    if (g->op != LITRYN_TEXT_SVG_PAINT)
    {
        return pdf_operation(w, g, index);
    }
    /* A figure is content; every other shape or image, and whatever defines a mask, decoration. */
    size_t figure_tag = g->figure && !w->mask_depth && w->structure && w->structure->line_tags &&
                                !pdf_scope_hidden(w, w->line_scope[g->before_line])
                            ? w->structure->line_tags[g->before_line]
                            : SIZE_MAX;
    if (figure_tag != SIZE_MAX && g->in_text && !w->order[g->before_line].repeated)
    {
        /* An object in its line with alternative text: its own Figure, as its U+FFFC is. */
        const size_t span = pdf_span_at(w, w->order[g->before_line].display, g->in_text_logical);
        const size_t tag = span != SIZE_MAX ? w->structure->spans[span].tag : SIZE_MAX;
        if (tag != SIZE_MAX && w->structure->tags[tag].role == LITRYN_TEXT_SVG_ROLE_FIGURE &&
            w->structure->spans[span].logical_start == g->in_text_logical)
        {
            figure_tag = tag;
        }
    }
    if (figure_tag != SIZE_MAX)
    {
        TRY(pdf_mark_content(w, figure_tag, w->structure->tags[figure_tag].key));
    }
    else
    {
        TRY(literal(w, "/Artifact BMC\n"));
    }
    TRY(literal(w, g->overprint ? "q\n/ov gs\n" : "q\n"));
    const litryn_u32 rgb = (litryn_u32)(g->rgb[0] << 16 | g->rgb[1] << 8 | g->rgb[2]);
    const litryn_path_segment *path = g->path ? g->path : g->outline_count ? g->outline : NULL;
    if (path)
    {
        if (!g->gradient.count)
        {
            TRY(pdf_color(w, rgb, &g->ink, g->outlined));
        }
        const size_t count = g->path ? g->path_count : g->outline_count;
        if (g->outlined && g->align)
        {
            /* An aligned stroke's clip: the outline, or the room around it without it. */
            if (g->align == 2)
            {
                litryn_path_segment room[5];
                stroke_room(g, room);
                TRY(pdf_path(w, room, 5, 0, 0));
            }
            TRY(pdf_path(w, path, count, g->left, g->top));
            TRY(literal(w, g->align == 2 ? "W* n\n" : "W n\n"));
        }
        if (gradient_stroke(g))
        {
            TRY(pdf_stroke_do(w, index));
        }
        else if (g->outlined)
        {
            /* An outline stroked as SVG strokes it: butt caps on open ends and mitred joins
             * unless written, up to SVG's miter limit, 4 (PDF's own default is 10). */
            TRY(pdf_path(w, path, count, g->left, g->top));
            TRY(pdf_stroke(w, g, true));
        }
        else
        {
            TRY(pdf_path(w, path, count, g->left, g->top));
            TRY(g->gradient.count ? pdf_shade(w, g, index, g->even_odd)
                                  : literal(w, g->even_odd ? "f*\n" : "f\n"));
        }
    }
    else if (g->image.encoded && g->image.format == LITRYN_TEXT_SVG_DRAWING)
    {
        /* A placed SVG's place: its drawing is the records after it. */
    }
    else if (g->image.encoded)
    {
        const litryn_text_svg_image *im = &g->image;
        const double clip[] = {(double)im->clip[0] / 4294967296.0,
                               (double)im->clip[1] / 4294967296.0,
                               (double)(im->clip[2] - im->clip[0]) / 4294967296.0,
                               (double)(im->clip[3] - im->clip[1]) / 4294967296.0};
        TRY(pdf_numbers(w, clip, 4));
        TRY(literal(w, "re W n\n"));
        /* PDF image sample rows start at the top of the unit square. Native
         * page coordinates point down; this negative local scale preserves it. A placed page's
         * form is its box as shown, in points from its lower left, scaled to the image. */
        double across = 1;
        double down = 1;
        if (im->format == LITRYN_TEXT_SVG_PDF)
        {
            const size_t k = placed_index(w, w->image_first[index]);
            if (k == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            across = (double)w->placed[k].size[0] / (double)LITRYN_PDF_UNIT;
            down = (double)w->placed[k].size[1] / (double)LITRYN_PDF_UNIT;
        }
        double matrix[] = {(double)(im->image[2] - im->image[0]) / 4294967296.0 / across,
                           0,
                           0,
                           -(double)(im->image[3] - im->image[1]) / 4294967296.0 / down,
                           (double)im->image[0] / 4294967296.0,
                           (double)im->image[3] / 4294967296.0};
        const unsigned o = pixel_file(im) ? im->colour.orientation : 0;
        if (o > 1)
        {
            TRY(pdf_orient(matrix, o));
        }
        TRY(pdf_numbers(w, matrix, 6));
        /* A placed page's content assumes a page's first state, not this one's: black in
         * DeviceGray, lines 1 unit wide, butt, mitred at 10, solid. */
        TRY(literal(w, im->format == LITRYN_TEXT_SVG_PDF ? "cm 0 g 0 G 1 w 0 J 0 j 10 M [] 0 d /im"
                                                         : "cm /im"));
        TRY(integer(w, index));
        TRY(literal(w, " Do\n"));
    }
    else
    {
        if (gradient_stroke(g))
        {
            ++w->work.graphics;
            TRY(pdf_stroke_do(w, index));
            return literal(w, "Q\nEMC\n");
        }
        if (g->line || !g->gradient.count)
        {
            TRY(pdf_color(w, rgb, &g->ink, g->line));
        }
        const double start[] = {(double)g->left / 4294967296.0, (double)g->top / 4294967296.0};
        TRY(pdf_numbers(w, start, 2));
        if (g->line)
        {
            TRY(literal(w, "m "));
            const double end[] = {(double)g->right / 4294967296.0,
                                  (double)g->bottom / 4294967296.0};
            TRY(pdf_numbers(w, end, 2));
            TRY(literal(w, "l "));
            TRY(pdf_stroke(w, g, false));
        }
        else
        {
            const double extent[] = {(double)(g->right - g->left) / 4294967296.0,
                                     (double)(g->bottom - g->top) / 4294967296.0};
            TRY(pdf_numbers(w, extent, 2));
            TRY(literal(w, g->gradient.count ? "re " : "re f\n"));
            if (g->gradient.count)
            {
                TRY(pdf_shade(w, g, index, g->even_odd));
            }
        }
    }
    ++w->work.graphics;
    return literal(w, "Q\nEMC\n");
}

static litryn_result pdf_operation(writer *w, const litryn_text_svg_graphic *g, size_t index)
{
    (void)index;
    switch (g->op)
    {
        case LITRYN_TEXT_SVG_OPEN:
            return pdf_open(w, g);
        case LITRYN_TEXT_SVG_CLOSE:
            if (!w->effect_depth)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (w->effect_stack[--w->effect_depth])
            {
                pdf_pop_form(w);
            }
            return literal(w, "Q\n");
        case LITRYN_TEXT_SVG_MASK_OPEN:
        {
            ++w->mask_depth;
            return pdf_push_form(w, w->next_form++);
        }
        case LITRYN_TEXT_SVG_MASK_CLOSE:
            if (!w->stream_depth)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            --w->mask_depth;
            pdf_pop_form(w);
            return LITRYN_OK;
        case LITRYN_TEXT_SVG_PAINT:
            break;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static litryn_result pdf_scope_entries(writer *, const litryn_text_svg_graphic *, size_t, size_t *);

/* The most masks any page holds: the size of a table of a page's masks. */
static size_t page_masks(const litryn_text_svg_graphic *graphics, size_t count)
{
    size_t most = 0, held = 0, page = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        held = graphics[i].page == page ? held : 0;
        page = graphics[i].page;
        held += graphics[i].op == LITRYN_TEXT_SVG_MASK_OPEN;
        most = held > most ? held : most;
    }
    return most;
}

/* The resource entries of every transparency group, by a dry pass over the same stream order. */
static litryn_result pdf_scope_resources(writer *w, const litryn_text_svg_graphic *graphics,
                                         size_t count)
{
    const size_t most = page_masks(graphics, count);
    size_t *masks = NULL;
    if (most)
    {
        if (most > SIZE_MAX / sizeof(*masks))
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_allocate(w->bytes.allocator, most * sizeof(*masks), _Alignof(size_t),
                            (void **)&masks));
    }
    const litryn_result r = pdf_scope_entries(w, graphics, count, masks);
    if (masks)
    {
        litryn_deallocate(w->bytes.allocator, masks, most * sizeof(*masks), _Alignof(size_t));
    }
    return r;
}

/* pdf_scope_resources's pass, `masks` holding each of a page's masks' form. */
static litryn_result pdf_scope_entries(writer *w, const litryn_text_svg_graphic *graphics,
                                       size_t count, size_t *masks)
{
    /* Mask ordinals restart per page; their forms are found the same way pdf_operation does. */
    size_t next_form = 0;
    size_t next_state = 0;
    size_t page = SIZE_MAX;
    size_t ordinal = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page != page)
        {
            page = g->page;
            ordinal = 0;
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            masks[ordinal++] = next_form++;
        }
        else if (g->op == LITRYN_TEXT_SVG_OPEN && scope_group(&g->scope))
        {
            TRY(literal(w, "/gs"));
            TRY(integer(w, next_state++));
            TRY(literal(w, " << /Type /ExtGState /ca "));
            TRY(number(w, (double)g->scope.opacity / 4294967296.0));
            TRY(literal(w, " /CA "));
            TRY(number(w, (double)g->scope.opacity / 4294967296.0));
            if (g->scope.mask)
            {
                if (g->scope.mask > ordinal)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                TRY(literal(w, " /SMask << /Type /Mask /S /Alpha /G "));
                TRY(pdf_reference(w, w->form_base + masks[g->scope.mask - 1] * 2));
                TRY(literal(w, ">>"));
            }
            else
            {
                TRY(literal(w, " /SMask /None"));
            }
            if (g->scope.blend)
            {
                TRY(literal(w, " /BM /"));
                TRY(literal(w, pdf_blends[g->scope.blend]));
            }
            TRY(literal(w, " >> "));
            ++next_form;
        }
    }
    return LITRYN_OK;
}

static size_t utf8_codepoint(const unsigned char *bytes, size_t length, litryn_u32 *out)
{
    const unsigned char c = bytes[0];
    const size_t need = c < 0x80 ? 1u : c >= 0xf0 ? 4u : c >= 0xe0 ? 3u : c >= 0xc0 ? 2u : 0u;
    if (!need || need > length)
    {
        *out = 0xfffd;
        return 1;
    }
    litryn_u32 value = need == 1 ? c : c & (0xffu >> (need + 1));
    for (size_t i = 1; i < need; ++i)
    {
        value = value << 6 | (bytes[i] & 0x3fu);
    }
    /* UTF-16 has no form for these, and ToUnicode is UTF-16. */
    *out = value > 0x10ffff || (value >= 0xd800 && value < 0xe000) ? 0xfffd : value;
    return need;
}

static litryn_result pdf_hex(writer *w, litryn_u32 value, unsigned digits)
{
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned i = digits; i-- > 0;)
    {
        const char digit = hex[(value >> (i * 4)) & 15u];
        TRY(append(w, &digit, 1));
    }
    return LITRYN_OK;
}

/* The link holding a cluster's first byte in one display, or SIZE_MAX. */
static size_t pdf_link_at(const writer *w, size_t display, size_t logical)
{
    const litryn_text_svg_structure *q = w->structure;
    size_t lo = 0;
    size_t hi = q ? q->link_count : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_svg_link *l = &q->links[mid];
        if (l->display < display ||
            (l->display == display && l->logical_start + l->logical_length <= logical))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < (q ? q->link_count : 0) && q->links[lo].display == display &&
                   q->links[lo].logical_start <= logical
               ? lo
               : SIZE_MAX;
}

/* The formula holding display's logical byte, or SIZE_MAX. */
static size_t pdf_formula_at(const writer *w, size_t display, size_t logical)
{
    const litryn_text_svg_structure *q = w->structure;
    size_t lo = 0;
    size_t hi = q ? q->formula_count : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_svg_formula *f = &q->formulas[mid];
        if (f->display < display ||
            (f->display == display && f->logical_start + f->logical_length <= logical))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < (q ? q->formula_count : 0) && q->formulas[lo].display == display &&
                   q->formulas[lo].logical_start <= logical
               ? lo
               : SIZE_MAX;
}

/* The span holding display's logical byte, or SIZE_MAX. */
static size_t pdf_span_at(const writer *w, size_t display, size_t logical)
{
    const litryn_text_svg_structure *q = w->structure;
    size_t lo = 0;
    size_t hi = q ? q->span_count : 0;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const litryn_text_svg_span *r = &q->spans[mid];
        if (r->display < display ||
            (r->display == display && r->logical_start + r->logical_length <= logical))
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < (q ? q->span_count : 0) && q->spans[lo].display == display &&
                   q->spans[lo].logical_start <= logical
               ? lo
               : SIZE_MAX;
}

/* One line's text, left to right as PDF text is: a reader applies bidi to it, and takes runs out
 * of order for separate words. Every cluster is placed on its own from native geometry at its own
 * size, and scaled across exactly the extent it paints, so a word's selection is where the word is
 * whatever justification, tracking or the shared Widths entry say. */
static litryn_result pdf_line_text(writer *w, const litryn_text_display_view *v, size_t line)
{
    const litryn_glyph_geometry_line *l = &v->lines[line];
    const litryn_text_svg_structure *q = w->structure;
    const size_t line_tag = q->line_tags ? q->line_tags[line] : SIZE_MAX;
    /* A repeated line is generated: no link is made of it, and its maths, read the same, is in no
     * element. */
    const bool repeated = w->order[line].repeated;
    const size_t display = repeated ? SIZE_MAX : w->order[line].display;
    size_t font = SIZE_MAX;
    size_t current = SIZE_MAX;
    size_t current_formula = SIZE_MAX;
    size_t current_span = SIZE_MAX;
    size_t item = SIZE_MAX;
    bool open = false;
    for (size_t i = l->first_cluster; i < l->first_cluster + l->cluster_count; ++i)
    {
        const litryn_text_display_cluster c_value = cluster_on(v, l->page, i);
        const litryn_text_display_cluster *c = &c_value;
        const litryn_u32 code = w->text_codes[i];
        if (code == UINT32_MAX)
        {
            continue;
        }
        /* A link's words are their own sequence, under its element, and so is maths, under its
         * Formula, read as its notation, and a span's, under its own (a Span or a note's Lbl). */
        const size_t link = pdf_link_at(w, display, c->logical_start);
        const size_t formula = pdf_formula_at(w, w->order[line].display, c->logical_start);
        const size_t span = pdf_span_at(w, display, c->logical_start);
        if (!open || link != current || formula != current_formula || span != current_span)
        {
            TRY(open ? literal(w, current_formula != SIZE_MAX ? "ET\nEMC\nEMC\n" : "ET\nEMC\n")
                     : LITRYN_OK);
            const litryn_text_svg_formula *f = formula != SIZE_MAX ? &q->formulas[formula] : NULL;
            const size_t tag = f && !repeated && f->tag != SIZE_MAX ? f->tag
                               : span != SIZE_MAX                   ? q->spans[span].tag
                               : link != SIZE_MAX && q->links[link].tag != SIZE_MAX
                                   ? q->links[link].tag
                                   : line_tag;
            if (tag == SIZE_MAX)
            {
                item = SIZE_MAX;
                TRY(literal(w, "/Artifact << /Type /Pagination >> BDC\n"));
            }
            else
            {
                item = w->item_count;
                TRY(pdf_mark_content(w, tag, c->logical_start));
            }
            if (f)
            {
                /* Inside it, a span whose text replaces the object's (ISO 32000-1 14.9.4). Maths
                 * broken across lines reads as its whole notation where it starts, and as
                 * nothing where it continues, as a hyphenated word reads once. */
                const bool starts = c->logical_start == f->logical_start;
                TRY(literal(w, "/Span << /ActualText "));
                TRY(pdf_text_string(w, f->text, starts ? f->text_length : 0));
                TRY(literal(w, " >> BDC\n"));
            }
            TRY(literal(w, "BT\n"));
            font = SIZE_MAX;
            current = link;
            current_formula = formula;
            current_span = span;
            open = true;
        }
        else if (item != SIZE_MAX && c->logical_start < w->items[item].key)
        {
            w->items[item].key = c->logical_start; /* A right-to-left run reads from its far end. */
        }
        const litryn_text_draw d_value = draw_on(v, l->page, c->geometry.first_glyph);
        const litryn_text_draw *d = &d_value;
        if (font != code / PDF_TEXT_CODES)
        {
            font = code / PDF_TEXT_CODES;
            TRY(literal(w, "/T"));
            TRY(integer(w, font));
            TRY(literal(w, " 1 Tf\n"));
        }
        const litryn_layout_unit left = c->geometry.inline_start < c->geometry.inline_end
                                            ? c->geometry.inline_start
                                            : c->geometry.inline_end;
        const litryn_layout_unit right = c->geometry.inline_start < c->geometry.inline_end
                                             ? c->geometry.inline_end
                                             : c->geometry.inline_start;
        const double size = (double)style_on(v, l->page, d->style).materialized_size / 4294967296.0;
        const int64_t width = w->text_entries[code].width;
        const double across =
            width > 0 ? (double)(right - left) / 4294967296.0 * 1000.0 / (double)width : size;
        const litryn_text_draw_style dst = style_on(v, l->page, d->style);
        double placement[] = {across,
                              0,
                              0,
                              -size,
                              (double)left / 4294967296.0,
                              (double)d->geometry.block_origin / 4294967296.0};
        if (litryn_text_draw_style_turned(&dst))
        {
            /* On a path: from its first glyph's place, in its axes as
             * litryn_text_svg_transform's matrix (-c negated whole: a rotation's size ty). */
            const double a = (double)dst.axes[0] / 4294967296.0,
                         b = (double)dst.axes[1] / 4294967296.0,
                         c_ = (double)(-dst.axes[2]) / 4294967296.0,
                         d_ = (double)dst.axes[3] / 4294967296.0;
            placement[0] = across * a;
            placement[1] = across * b;
            placement[2] = size * c_;
            placement[3] = -size * d_;
            placement[4] = (double)d->geometry.inline_origin / 4294967296.0;
        }
        TRY(pdf_numbers(w, placement, 6));
        TRY(literal(w, "Tm <"));
        TRY(pdf_hex(w, code % PDF_TEXT_CODES + 1u, 2));
        TRY(literal(w, "> Tj\n"));
    }
    return open ? literal(w, current_formula != SIZE_MAX ? "ET\nEMC\nEMC\n" : "ET\nEMC\n")
                : LITRYN_OK;
}

static litryn_result pdf_replay_scope(writer *w, size_t scope)
{
    if (scope == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(pdf_replay_scope(w, w->scope_parent[scope]));
    return pdf_scope_state(w, &w->graphics[scope].scope);
}

/* A line's point in the page's default user space: its scopes applied inner to outer, once, then
 * the page's own map from inches down to points up. */
static void pdf_user_point(const writer *w, const litryn_text_display_view *v, size_t line,
                           double x, double y, double out[2])
{
    for (size_t scope = w->line_scope[line]; scope != SIZE_MAX; scope = w->scope_parent[scope])
    {
        const litryn_affine *m = &w->graphics[scope].scope.matrix;
        const double X = (double)m->a / 4294967296.0 * x + (double)m->c / 4294967296.0 * y +
                         (double)m->e / 4294967296.0;
        const double Y = (double)m->b / 4294967296.0 * x + (double)m->d / 4294967296.0 * y +
                         (double)m->f / 4294967296.0;
        x = X;
        y = Y;
    }
    const litryn_page_box *box = &v->page_boxes[v->lines[line].page];
    out[0] = x * 72;
    out[1] = (double)box->paper_height / 4294967296.0 * 72 - y * 72;
}

/* Nothing of it can show: its text is not offered either. */
static bool pdf_scope_hidden(const writer *w, size_t scope)
{
    for (; scope != SIZE_MAX; scope = w->scope_parent[scope])
    {
        const litryn_text_svg_scope *s = &w->graphics[scope].scope;
        if ((s->clipped && !s->clip_count) || !s->opacity)
        {
            return true;
        }
    }
    return false;
}

/* The page's text, after everything it paints: the text draws nothing, so its place in the stream
 * cannot change a pixel, and it follows reading order where paint follows the tree. Each line
 * takes the maps and clips of the scopes it paints in. Opacity and masks change no position, and
 * a form they would need is not opened for text. */
static litryn_result pdf_page_text(writer *w, const litryn_text_display_view *v, size_t page)
{
    const litryn_glyph_geometry_page *p = &v->pages[page];
    size_t current = SIZE_MAX;
    for (size_t i = p->first_line; i < p->first_line + p->line_count; ++i)
    {
        const size_t line = w->page_lines[i];
        const size_t scope = w->line_scope[line];
        if (pdf_scope_hidden(w, scope))
        {
            continue;
        }
        if (scope != current)
        {
            TRY(current != SIZE_MAX ? literal(w, "Q\n") : LITRYN_OK);
            if (scope != SIZE_MAX)
            {
                TRY(literal(w, "q\n"));
                TRY(pdf_replay_scope(w, scope));
            }
            current = scope;
        }
        TRY(pdf_line_text(w, v, line));
    }
    return current != SIZE_MAX ? literal(w, "Q\n") : LITRYN_OK;
}

static litryn_result pdf_text_objects(writer *w, size_t *offsets)
{
    if (!w->text_entry_count)
    {
        return LITRYN_OK;
    }
    TRY(pdf_object(w, offsets, w->text_procedure));
    TRY(literal(w, "<< "));
    TRY(pdf_body_begin(w));
    TRY(literal(w, "0 0 d0\n"));
    TRY(pdf_body_end(w, offsets, w->text_procedure + 1));
    for (size_t font = 0; font * PDF_TEXT_CODES < w->text_entry_count; ++font)
    {
        const size_t first = font * PDF_TEXT_CODES;
        const size_t count = w->text_entry_count - first < PDF_TEXT_CODES
                                 ? w->text_entry_count - first
                                 : PDF_TEXT_CODES;
        const size_t id = w->text_font_base + font * 3;
        TRY(pdf_object(w, offsets, id));
        TRY(literal(
            w, "<< /Type /Font /Subtype /Type3 /FontBBox [0 -220 1000 800] /FontMatrix [.001 0 0 "
               ".001 0 0] /CharProcs << /c "));
        TRY(pdf_reference(w, w->text_procedure));
        TRY(literal(w, ">> /Encoding << /Type /Encoding /Differences [0 /c"));
        for (size_t i = 0; i < count; ++i)
        {
            TRY(literal(w, " /c"));
        }
        TRY(literal(w, "] >> /FirstChar 0 /LastChar "));
        TRY(integer(w, count));
        TRY(literal(w, " /Widths [500 "));
        for (size_t i = 0; i < count; ++i)
        {
            TRY(signed_integer(w, w->text_entries[first + i].width));
            TRY(literal(w, " "));
        }
        TRY(literal(w, "] /Resources << >> /ToUnicode "));
        TRY(pdf_reference(w, id + 1));
        TRY(literal(w, ">>\nendobj\n"));
        TRY(pdf_object(w, offsets, id + 1));
        TRY(literal(w, "<< "));
        TRY(pdf_body_begin(w));
        TRY(literal(w, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
                       "/CMapName /Litryn def /CMapType 2 def\n1 begincodespacerange\n"
                       "<00> <FF>\nendcodespacerange\n"));
        for (size_t i = 0; i < count; ++i)
        {
            if (i % 100 == 0)
            {
                TRY(i ? literal(w, "endbfchar\n") : LITRYN_OK);
                TRY(integer(w, count - i < 100 ? count - i : 100));
                TRY(literal(w, " beginbfchar\n"));
            }
            const pdf_text_entry *e = &w->text_entries[first + i];
            TRY(literal(w, "<"));
            TRY(pdf_hex(w, (litryn_u32)i + 1u, 2));
            TRY(literal(w, "> <"));
            for (size_t at = 0; at < e->length;)
            {
                litryn_u32 value = 0;
                at += utf8_codepoint(e->text + at, e->length - at, &value);
                if (value >= 0x10000)
                {
                    value -= 0x10000;
                    TRY(pdf_hex(w, 0xd800u + (value >> 10), 4));
                    TRY(pdf_hex(w, 0xdc00u + (value & 0x3ffu), 4));
                }
                else
                {
                    TRY(pdf_hex(w, value, 4));
                }
            }
            TRY(literal(w, ">\n"));
        }
        TRY(literal(w, "endbfchar\nendcmap\nend end\n"));
        TRY(pdf_body_end(w, offsets, id + 2));
    }
    return LITRYN_OK;
}

/* An array only this PDF's emission holds, charged to the storage budget like every other. */
static litryn_result pdf_plan_array(writer *w, size_t slot, size_t count, size_t width,
                                    size_t alignment, void **out)
{
    if (!count)
    {
        return LITRYN_OK;
    }
    if (count > (w->limits.storage_bytes - w->temporary_bytes) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, count * width, alignment, out));
    w->plan_sizes[slot] = count * width;
    w->temporary_bytes += count * width;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    return LITRYN_OK;
}

/* Give every displayed cluster a code, one per distinct text. Temporary, sized by the input. */
static litryn_result pdf_text_index(writer *w, const litryn_text_display_view *v)
{
    if (!v->cluster_count)
    {
        return LITRYN_OK;
    }
    if (v->cluster_count > SIZE_MAX / 8 / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_allocator a = w->bytes.allocator;
    const size_t slots = v->cluster_count * 2 + 1;
    TRY(pdf_plan_array(w, 4, v->cluster_count, sizeof(litryn_u32), _Alignof(litryn_u32),
                       (void **)&w->text_codes));
    TRY(pdf_plan_array(w, 5, v->cluster_count, sizeof(pdf_text_entry), _Alignof(pdf_text_entry),
                       (void **)&w->text_entries));
    if (slots > (w->limits.storage_bytes - w->temporary_bytes) / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    size_t *table = NULL;
    TRY(litryn_allocate(a, slots * sizeof(size_t), _Alignof(size_t), (void **)&table));
    memset(table, 0, slots * sizeof(size_t));
    if (w->temporary_bytes + slots * sizeof(size_t) > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes + slots * sizeof(size_t);
    }
    litryn_result r = LITRYN_OK;
    size_t cluster_page = 0;
    for (size_t i = 0; r == LITRYN_OK && i < v->cluster_count; ++i)
    {
        const litryn_text_display_page_records *records =
            litryn_text_display_seek(v, &cluster_page, i, 0);
        const litryn_text_display_cluster c_value =
            litryn_text_display_page_cluster(records, i - records->first_cluster);
        const litryn_text_display_cluster *c = &c_value;
        w->text_codes[i] = UINT32_MAX;
        if (!c->text_length || !v->display || c->geometry.suppressed || c->geometry.display_empty ||
            c->geometry.first_glyph >= v->draw_count || c->text_start > v->display_length ||
            c->text_length > v->display_length - c->text_start)
        {
            continue;
        }
        /* A cluster with no logical bytes is the hyphen a line break inserted. It reads as U+00AD,
         * PDF's incidental hyphen, so the word it divides is still one word (ISO 32000 14.8.2.2).
         */
        static const unsigned char incidental[] = {0xc2, 0xad};
        const bool inserted = !c->logical_length;
        const unsigned char *text = inserted ? incidental : v->display + c->text_start;
        const size_t text_length = inserted ? sizeof(incidental) : c->text_length;
        litryn_u64 hash = UINT64_C(14695981039346656037);
        for (size_t k = 0; k < text_length; ++k)
        {
            hash = (hash ^ text[k]) * UINT64_C(1099511628211);
        }
        size_t at = (size_t)(hash % slots);
        while (table[at])
        {
            const pdf_text_entry *e = &w->text_entries[table[at] - 1];
            if (e->length == text_length && !memcmp(e->text, text, e->length))
            {
                break;
            }
            at = (at + 1) % slots;
        }
        if (!table[at])
        {
            const litryn_text_draw first = draw_on(v, cluster_page, c->geometry.first_glyph);
            const litryn_layout_unit size =
                style_on(v, cluster_page, first.style).materialized_size;
            const litryn_layout_unit extent =
                c->geometry.inline_end > c->geometry.inline_start
                    ? c->geometry.inline_end - c->geometry.inline_start
                    : c->geometry.inline_start - c->geometry.inline_end;
            w->text_entries[w->text_entry_count++] = (pdf_text_entry){
                text, text_length,
                size > 0 ? (int64_t)((double)extent / (double)size * 1000.0 + 0.5) : 0};
            table[at] = w->text_entry_count;
        }
        w->text_codes[i] = (litryn_u32)(table[at] - 1);
    }
    litryn_deallocate(a, table, slots * sizeof(size_t), _Alignof(size_t));
    return r;
}

/* Which scopes each line paints in, and each page's lines in reading order. */
static litryn_result pdf_plan(writer *w, const litryn_text_display_view *v)
{
    TRY(pdf_plan_array(w, 0, v->line_count, sizeof(size_t), _Alignof(size_t),
                       (void **)&w->line_scope));
    TRY(pdf_plan_array(w, 1, w->graphic_count, sizeof(size_t), _Alignof(size_t),
                       (void **)&w->scope_parent));
    TRY(pdf_plan_array(w, 2, v->line_count, sizeof(size_t), _Alignof(size_t),
                       (void **)&w->page_lines));
    TRY(pdf_plan_array(w, 3, v->page_count, sizeof(size_t), _Alignof(size_t),
                       (void **)&w->page_cursor));
    size_t stack[sizeof(w->effect_stack) / sizeof(w->effect_stack[0])];
    size_t depth = 0;
    size_t next = 0;
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        w->scope_parent[i] = SIZE_MAX;
    }
    for (size_t l = 0; l <= v->line_count; ++l)
    {
        /* The final pass closes what follows the last line. */
        while (next < w->graphic_count &&
               (l == v->line_count || w->graphics[next].page < v->lines[l].page ||
                (w->graphics[next].page == v->lines[l].page && w->graphics[next].before_line <= l)))
        {
            const litryn_text_svg_graphic *g = &w->graphics[next];
            if (g->op == LITRYN_TEXT_SVG_OPEN)
            {
                if (depth == sizeof(stack) / sizeof(stack[0]))
                {
                    return LITRYN_ERROR_LIMIT;
                }
                w->scope_parent[next] = depth ? stack[depth - 1] : SIZE_MAX;
                stack[depth++] = next;
            }
            else if (g->op == LITRYN_TEXT_SVG_CLOSE)
            {
                if (!depth)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                --depth;
            }
            ++next;
        }
        if (l < v->line_count)
        {
            w->line_scope[l] = depth ? stack[depth - 1] : SIZE_MAX;
        }
    }
    if (!v->line_count)
    {
        return LITRYN_OK;
    }
    const litryn_text_svg_structure *structure = w->structure;
    if (!structure || !structure->logical)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = 0; p < v->page_count; ++p)
    {
        w->page_cursor[p] = v->pages[p].first_line;
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const size_t line = structure->logical[i];
        if (line >= v->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t page = v->lines[line].page;
        if (w->page_cursor[page] == v->pages[page].first_line + v->pages[page].line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not a permutation of the lines. */
        }
        w->page_lines[w->page_cursor[page]++] = line;
    }
    return LITRYN_OK;
}

/* A link's extent on each line, from the clusters native layout placed: one annotation per visually
 * contiguous run, so a wrapped link has one for each line and bidi may divide it further. Counted
 * first, because object numbers are fixed before anything is written. */
static litryn_result pdf_plan_links(writer *w, const litryn_text_display_view *v)
{
    size_t sequences = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        size_t count = 0;
        for (size_t p = 0; p < v->page_count; ++p)
        {
            if (pass)
            {
                w->page_fragments[p] = count;
            }
            const litryn_glyph_geometry_page *page = &v->pages[p];
            for (size_t i = page->first_line; i < page->first_line + page->line_count; ++i)
            {
                const size_t line = w->page_lines[i];
                if (pdf_scope_hidden(w, w->line_scope[line]))
                {
                    continue;
                }
                const litryn_glyph_geometry_line *l = &v->lines[line];
                size_t current = SIZE_MAX;
                size_t current_formula = SIZE_MAX;
                size_t current_span = SIZE_MAX;
                bool started = false;
                for (size_t c = l->first_cluster; c < l->first_cluster + l->cluster_count; ++c)
                {
                    const litryn_text_display_cluster cluster_value = cluster_on(v, l->page, c);
                    const litryn_text_display_cluster *cluster = &cluster_value;
                    if (w->text_codes[c] == UINT32_MAX)
                    {
                        continue;
                    }
                    const size_t link =
                        w->order[line].repeated
                            ? SIZE_MAX
                            : pdf_link_at(w, w->order[line].display, cluster->logical_start);
                    /* As pdf_line_text opens them: a link's, a formula's and a span's are their
                     * own. */
                    const size_t formula =
                        pdf_formula_at(w, w->order[line].display, cluster->logical_start);
                    const size_t span =
                        w->order[line].repeated
                            ? SIZE_MAX
                            : pdf_span_at(w, w->order[line].display, cluster->logical_start);
                    sequences += !started || link != current || formula != current_formula ||
                                 span != current_span;
                    current_formula = formula;
                    current_span = span;
                    started = true;
                    const litryn_layout_unit a = cluster->geometry.inline_start;
                    const litryn_layout_unit b = cluster->geometry.inline_end;
                    const litryn_layout_unit left = a < b ? a : b;
                    const litryn_layout_unit right = a < b ? b : a;
                    if (link != current && link != SIZE_MAX)
                    {
                        if (pass)
                        {
                            pdf_fragment f = {
                                .link = link, .line = line, .left = left, .right = right};
                            f.turned = l->turned &&
                                       litryn_text_display_cluster_turn(&v->page_records[l->page],
                                                                        cluster, &f.turn);
                            w->fragments[count] = f;
                        }
                        ++count;
                    }
                    else if (link != SIZE_MAX && pass)
                    {
                        pdf_fragment *f = &w->fragments[count - 1];
                        f->left = left < f->left ? left : f->left;
                        f->right = right > f->right ? right : f->right;
                    }
                    current = link;
                }
            }
        }
        if (!pass)
        {
            w->fragment_count = count;
            TRY(pdf_plan_array(w, 6, count, sizeof(pdf_fragment), _Alignof(pdf_fragment),
                               (void **)&w->fragments));
            TRY(pdf_plan_array(w, 7, v->page_count + 1, sizeof(size_t), _Alignof(size_t),
                               (void **)&w->page_fragments));
            for (size_t g = 0; g < w->graphic_count; ++g)
            {
                sequences += w->graphics[g].op == LITRYN_TEXT_SVG_PAINT && w->graphics[g].figure;
            }
            const size_t tags = w->structure ? w->structure->tag_count : 0;
            TRY(pdf_plan_array(w, 8, sequences, sizeof(pdf_item), _Alignof(pdf_item),
                               (void **)&w->items));
            TRY(pdf_plan_array(w, 9, v->page_count + 1, sizeof(size_t), _Alignof(size_t),
                               (void **)&w->page_items));
            size_t **tag_arrays[] = {&w->tag_first, &w->tag_last, &w->tag_next_child,
                                     &w->tag_first_child, &w->tag_last_child};
            for (size_t k = 0; k < 5; ++k)
            {
                TRY(pdf_plan_array(w, 10 + k, tags, sizeof(size_t), _Alignof(size_t),
                                   (void **)tag_arrays[k]));
                for (size_t t = 0; t < tags; ++t)
                {
                    (*tag_arrays[k])[t] = SIZE_MAX;
                }
            }
            size_t **form_arrays[] = {&w->form_first, &w->form_last, &w->form_mcids};
            for (size_t k = 0; k < 3; ++k)
            {
                TRY(pdf_plan_array(w, 15 + k, w->form_count, sizeof(size_t), _Alignof(size_t),
                                   (void **)form_arrays[k]));
                for (size_t f = 0; f < w->form_count; ++f)
                {
                    (*form_arrays[k])[f] = k == 2 ? 0 : SIZE_MAX;
                }
            }
            if (tags > SIZE_MAX - sequences - count)
            {
                return LITRYN_ERROR_LIMIT;
            }
            TRY(pdf_plan_array(w, 18, tags + sequences + count, sizeof(pdf_kid), _Alignof(pdf_kid),
                               (void **)&w->kids));
            TRY(pdf_plan_array(w, 19, tags, 1, 1, (void **)&w->tag_used));
            if (tags)
            {
                memset(w->tag_used, 0, tags);
            }
            TRY(pdf_plan_array(w, 20, tags, sizeof(size_t), _Alignof(size_t),
                               (void **)&w->tag_first_fragment));
            TRY(pdf_plan_array(w, 21, count, sizeof(size_t), _Alignof(size_t),
                               (void **)&w->fragment_next));
            for (size_t t = 0; t < tags; ++t)
            {
                w->tag_first_fragment[t] = SIZE_MAX;
            }
            for (size_t t = 0; t < tags; ++t)
            {
                const size_t parent = w->structure->tags[t].parent;
                if ((unsigned)w->structure->tags[t].role >= LITRYN_TEXT_SVG_ROLE_COUNT)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (parent == SIZE_MAX)
                {
                    continue;
                }
                if (parent >= t)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                if (w->tag_last_child[parent] == SIZE_MAX)
                {
                    w->tag_first_child[parent] = t;
                }
                else
                {
                    w->tag_next_child[w->tag_last_child[parent]] = t;
                }
                w->tag_last_child[parent] = t;
            }
            /* Each titled heading read on some line is a bookmark, going to the first. */
            size_t marks = 0;
            for (size_t t = 0; t < tags; ++t)
            {
                marks += w->structure->tags[t].role == LITRYN_TEXT_SVG_ROLE_H &&
                         w->structure->tags[t].title_length;
            }
            TRY(pdf_plan_array(w, 22, marks, sizeof(pdf_mark), _Alignof(pdf_mark),
                               (void **)&w->marks));
            w->mark_count = 0;
            for (size_t t = 0; t < tags && marks; ++t)
            {
                if (w->structure->tags[t].role == LITRYN_TEXT_SVG_ROLE_H &&
                    w->structure->tags[t].title_length)
                {
                    w->marks[w->mark_count++] = (pdf_mark){t,        SIZE_MAX, SIZE_MAX, SIZE_MAX,
                                                           SIZE_MAX, SIZE_MAX, SIZE_MAX, 0};
                }
            }
            for (size_t i = 0; marks && i < v->line_count; ++i)
            {
                const size_t line = w->structure->logical[i];
                const size_t tag =
                    w->structure->line_tags ? w->structure->line_tags[line] : SIZE_MAX;
                if (tag == SIZE_MAX || w->order[line].omitted || w->order[line].repeated ||
                    pdf_scope_hidden(w, w->line_scope[line]))
                {
                    continue;
                }
                const size_t k = pdf_mark_of(w, tag);
                if (k != SIZE_MAX && w->marks[k].line == SIZE_MAX)
                {
                    w->marks[k].line = line;
                }
            }
            size_t read = 0;
            for (size_t k = 0; k < w->mark_count; ++k)
            {
                if (w->marks[k].line != SIZE_MAX)
                {
                    w->marks[read++] = w->marks[k];
                }
            }
            w->mark_count = read;
        }
        else
        {
            w->page_fragments[v->page_count] = count;
        }
    }
    return LITRYN_OK;
}

/* Every array the PDF's pass before the pages holds, and the budget they took. */
static void pdf_text_release(writer *w)
{
    const litryn_allocator a = w->bytes.allocator;
#define RELEASE(field, slot, T) \
    if (w->plan_sizes[slot]) \
    { \
        litryn_deallocate(a, w->field, w->plan_sizes[slot], _Alignof(T)); \
        w->temporary_bytes -= w->plan_sizes[slot]; \
        w->plan_sizes[slot] = 0; \
    }
    RELEASE(line_scope, 0, size_t)
    RELEASE(scope_parent, 1, size_t)
    RELEASE(page_lines, 2, size_t)
    RELEASE(page_cursor, 3, size_t)
    RELEASE(text_codes, 4, litryn_u32)
    RELEASE(text_entries, 5, pdf_text_entry)
    RELEASE(fragments, 6, pdf_fragment)
    RELEASE(page_fragments, 7, size_t)
    RELEASE(items, 8, pdf_item)
    RELEASE(page_items, 9, size_t)
    RELEASE(tag_first, 10, size_t)
    RELEASE(tag_last, 11, size_t)
    RELEASE(tag_next_child, 12, size_t)
    RELEASE(tag_first_child, 13, size_t)
    RELEASE(tag_last_child, 14, size_t)
    RELEASE(form_first, 15, size_t)
    RELEASE(form_last, 16, size_t)
    RELEASE(form_mcids, 17, size_t)
    RELEASE(kids, 18, pdf_kid)
    RELEASE(tag_used, 19, unsigned char)
    RELEASE(tag_first_fragment, 20, size_t)
    RELEASE(fragment_next, 21, size_t)
    RELEASE(marks, 22, pdf_mark)
#undef RELEASE
}

/* A text string: UTF-16BE with its mark, in hex, needing no further escape. */
static litryn_result pdf_text_string(writer *w, const unsigned char *text, size_t length)
{
    TRY(literal(w, "<FEFF"));
    for (size_t at = 0; at < length;)
    {
        litryn_u32 value = 0;
        at += utf8_codepoint(text + at, length - at, &value);
        if (value >= 0x10000)
        {
            value -= 0x10000;
            TRY(pdf_hex(w, 0xd800u + (value >> 10), 4));
            TRY(pdf_hex(w, 0xdc00u + (value & 0x3ffu), 4));
        }
        else
        {
            TRY(pdf_hex(w, value, 4));
        }
    }
    return literal(w, ">");
}

/* A language tag is ASCII letters, digits and hyphens by the time it arrives here. */
static litryn_result pdf_language(writer *w, const unsigned char *language, size_t length)
{
    TRY(literal(w, "("));
    TRY(append(w, (const char *)language, length));
    return literal(w, ")");
}

static litryn_result pdf_mcr(writer *w, const pdf_item *item)
{
    TRY(literal(w, "<< /Type /MCR /Pg "));
    TRY(pdf_reference(w, w->page_object_base + item->page * 3));
    if (item->form != SIZE_MAX)
    {
        TRY(literal(w, "/Stm "));
        TRY(pdf_reference(w, w->form_base + item->form * 2));
    }
    TRY(literal(w, "/MCID "));
    TRY(integer(w, item->mcid));
    return literal(w, " >> ");
}

static void pdf_order_kids(pdf_kid *kids, size_t count)
{
    size_t gap = 1;
    while (gap < count / 3)
    {
        gap = gap * 3 + 1;
    }
    for (; gap; gap /= 3)
    {
        for (size_t i = gap; i < count; ++i)
        {
            const pdf_kid held = kids[i];
            size_t j = i;
            for (; j >= gap && kids[j - gap].key > held.key; j -= gap)
            {
                kids[j] = kids[j - gap];
            }
            kids[j] = held;
        }
    }
}

/* The structure tree, in logical order, after everything it points to has its number. The tree
 * reads the document; pages and paint are only what its leaves point into. An element with nothing
 * placed under it, overset or never composed, has no place in the tree. */
static litryn_result pdf_structure_objects(writer *w, const litryn_text_display_view *v,
                                           size_t *offsets)
{
    const litryn_text_svg_structure *q = w->structure;
    /* Fragments are recorded only for a structure: none to place without one. */
    if (!q && w->fragment_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t tags = q ? q->tag_count : 0;
    const size_t fragments = q ? w->fragment_count : 0;
    const size_t document = w->struct_root + 2;
    const size_t tag_base = w->struct_root + 3;
    for (size_t i = fragments; i-- > 0;)
    {
        const size_t tag = q->links[w->fragments[i].link].tag;
        if (tag != SIZE_MAX)
        {
            w->fragment_next[i] = w->tag_first_fragment[tag];
            w->tag_first_fragment[tag] = i;
        }
    }
    for (size_t t = tags; t-- > 0;)
    {
        w->tag_used[t] |= w->tag_first[t] != SIZE_MAX;
        if (w->tag_used[t] && q->tags[t].parent != SIZE_MAX)
        {
            w->tag_used[q->tags[t].parent] = 1;
        }
    }
    /* Every cell of a row that is read, an empty one too, so the cells keep their columns. */
    for (size_t t = 0; t < tags; ++t)
    {
        const litryn_text_svg_role role = q->tags[t].role;
        if ((role == LITRYN_TEXT_SVG_ROLE_TH || role == LITRYN_TEXT_SVG_ROLE_TD) &&
            q->tags[t].parent != SIZE_MAX && w->tag_used[q->tags[t].parent])
        {
            w->tag_used[t] = 1;
        }
    }
    TRY(pdf_object(w, offsets, w->struct_root));
    TRY(literal(w, "<< /Type /StructTreeRoot /K "));
    TRY(pdf_reference(w, document));
    TRY(literal(w, "/ParentTree "));
    TRY(pdf_reference(w, w->struct_root + 1));
    TRY(literal(w, "/ParentTreeNextKey "));
    TRY(integer(w, v->page_count + w->form_count + w->fragment_count));
    TRY(literal(w, " >>\nendobj\n"));
    /* The number tree: each stream's MCIDs in order, then each annotation's own entry. */
    TRY(pdf_object(w, offsets, w->struct_root + 1));
    TRY(literal(w, "<< /Nums [ "));
    for (size_t p = 0; p < v->page_count; ++p)
    {
        TRY(integer(w, p));
        TRY(literal(w, " [ "));
        for (size_t i = w->page_items[p]; i < w->page_items[p + 1]; ++i)
        {
            if (w->items[i].form == SIZE_MAX)
            {
                TRY(pdf_reference(w, tag_base + w->items[i].tag));
            }
        }
        TRY(literal(w, "] "));
    }
    for (size_t f = 0; f < w->form_count; ++f)
    {
        if (!w->form_mcids[f])
        {
            continue;
        }
        TRY(integer(w, v->page_count + f));
        TRY(literal(w, " [ "));
        for (size_t i = w->form_first[f]; i != SIZE_MAX; i = w->items[i].next_of_form)
        {
            TRY(pdf_reference(w, tag_base + w->items[i].tag));
        }
        TRY(literal(w, "] "));
    }
    for (size_t i = 0; i < fragments; ++i)
    {
        const size_t tag = q->links[w->fragments[i].link].tag;
        if (tag != SIZE_MAX)
        {
            TRY(integer(w, v->page_count + w->form_count + i));
            TRY(literal(w, " "));
            TRY(pdf_reference(w, tag_base + tag));
        }
    }
    TRY(literal(w, "] >>\nendobj\n"));
    TRY(pdf_object(w, offsets, document));
    TRY(literal(w, "<< /Type /StructElem /S /Document /P "));
    TRY(pdf_reference(w, w->struct_root));
    TRY(literal(w, "/K [ "));
    for (size_t t = 0; t < tags; ++t)
    {
        if (q->tags[t].parent == SIZE_MAX && w->tag_used[t])
        {
            TRY(pdf_reference(w, tag_base + t));
        }
    }
    TRY(literal(w, "] >>\nendobj\n"));
    size_t files = 0; /* Formulas with MathML before this element. */
    for (size_t t = 0; t < tags; ++t)
    {
        const litryn_text_svg_tag *tag = &q->tags[t];
        /* An associated file is PDF 2.0's: PDF/X-4, on PDF 1.6, writes none. */
        const bool file =
            tag->role == LITRYN_TEXT_SVG_ROLE_FORMULA && tag->mathml_length && !w->pdfx;
        files += file;
        TRY(pdf_object(w, offsets, tag_base + t));
        if (!w->tag_used[t])
        {
            TRY(literal(w, "null\nendobj\n"));
            continue;
        }
        size_t kids = 0;
        for (size_t i = w->tag_first[t]; i != SIZE_MAX; i = w->items[i].next_of_tag)
        {
            w->kids[kids++] = (pdf_kid){w->items[i].key, i, 0};
        }
        for (size_t c = w->tag_first_child[t]; c != SIZE_MAX; c = w->tag_next_child[c])
        {
            if (w->tag_used[c])
            {
                /* Blocks read in array order, after any content of their own; a figure's
                 * caption before or after its picture, as written. */
                const litryn_text_svg_role role = q->tags[c].role;
                const size_t key =
                    role == LITRYN_TEXT_SVG_ROLE_LINK || role == LITRYN_TEXT_SVG_ROLE_FORMULA ||
                            role == LITRYN_TEXT_SVG_ROLE_SPAN ||
                            role == LITRYN_TEXT_SVG_ROLE_NOTE ||
                            (role == LITRYN_TEXT_SVG_ROLE_FIGURE && pdf_text_role(tag->role)) ||
                            (role == LITRYN_TEXT_SVG_ROLE_CAPTION &&
                             tag->role == LITRYN_TEXT_SVG_ROLE_FIGURE)
                        ? q->tags[c].key
                        : SIZE_MAX / 2 + c;
                w->kids[kids++] = (pdf_kid){key, c, 1};
            }
        }
        size_t ordinal = 0;
        for (size_t i = w->tag_first_fragment[t]; i != SIZE_MAX; i = w->fragment_next[i])
        {
            w->kids[kids++] = (pdf_kid){SIZE_MAX / 4 * 3 + ordinal++, i, 2};
        }
        pdf_order_kids(w->kids, kids);
        TRY(literal(w, "<< /Type /StructElem /S /"));
        TRY(literal(w, pdf_roles[tag->role]));
        if (tag->role == LITRYN_TEXT_SVG_ROLE_H)
        {
            TRY(integer(w, tag->level));
        }
        TRY(literal(w, " /P "));
        TRY(pdf_reference(w, tag->parent == SIZE_MAX ? document : tag_base + tag->parent));
        if (tag->alt)
        {
            TRY(literal(w, "/Alt "));
            TRY(pdf_text_string(w, tag->alt, tag->alt_length));
            TRY(literal(w, " "));
        }
        if (tag->language)
        {
            TRY(literal(w, "/Lang "));
            TRY(pdf_language(w, tag->language, tag->language_length));
            TRY(literal(w, " "));
        }
        if (file)
        {
            /* Its MathML, a supplement to the formula (ISO 32000-2 14.13, as PDF/UA-2 reads
             * maths); a PDF 1.7 reader ignores the key. */
            TRY(literal(w, "/AF ["));
            TRY(pdf_reference(w, w->mathml_object + 2 * (files - 1)));
            TRY(literal(w, "] "));
        }
        if (tag->boxed)
        {
            const double corners[4][2] = {
                {(double)tag->box[0] / 4294967296.0, (double)tag->box[1] / 4294967296.0},
                {(double)tag->box[2] / 4294967296.0, (double)tag->box[1] / 4294967296.0},
                {(double)tag->box[0] / 4294967296.0, (double)tag->box[3] / 4294967296.0},
                {(double)tag->box[2] / 4294967296.0, (double)tag->box[3] / 4294967296.0}};
            double box[4] = {0, 0, 0, 0};
            for (size_t k = 0; k < 4; ++k)
            {
                double at[2];
                pdf_user_point(w, v, tag->line, corners[k][0], corners[k][1], at);
                box[0] = !k || at[0] < box[0] ? at[0] : box[0];
                box[1] = !k || at[1] < box[1] ? at[1] : box[1];
                box[2] = !k || at[0] > box[2] ? at[0] : box[2];
                box[3] = !k || at[1] > box[3] ? at[1] : box[3];
            }
            TRY(literal(w, "/A << /O /Layout /BBox ["));
            TRY(pdf_numbers(w, box, 4));
            TRY(literal(w, "] >> "));
        }
        if (tag->role == LITRYN_TEXT_SVG_ROLE_TH || tag->role == LITRYN_TEXT_SVG_ROLE_TD)
        {
            /* Its place in the table's grid (PDF 32000-1 14.8.5.7). */
            TRY(literal(w, "/A << /O /Table "));
            if (tag->row_span > 1)
            {
                TRY(literal(w, "/RowSpan "));
                TRY(integer(w, tag->row_span));
                TRY(literal(w, " "));
            }
            if (tag->column_span > 1)
            {
                TRY(literal(w, "/ColSpan "));
                TRY(integer(w, tag->column_span));
                TRY(literal(w, " "));
            }
            if (tag->role == LITRYN_TEXT_SVG_ROLE_TH)
            {
                TRY(literal(w, "/Scope /Column "));
            }
            TRY(literal(w, ">> "));
        }
        if (tag->continues)
        {
            /* It continues the paragraph before the block it follows (LANGUAGE §12): a user
             * property, which no standard attribute says (PDF 32000-1 14.8.5.8). */
            TRY(literal(w, "/A << /O /UserProperties /P [ << /N (Continues) /V true >> ] >> "));
        }
        TRY(literal(w, "/K [ "));
        for (size_t k = 0; k < kids; ++k)
        {
            const pdf_kid *kid = &w->kids[k];
            if (kid->kind == 0)
            {
                TRY(pdf_mcr(w, &w->items[kid->index]));
            }
            else if (kid->kind == 1)
            {
                TRY(pdf_reference(w, tag_base + kid->index));
            }
            else if (!w->pdfx) /* PDF/X-4 writes no link annotation. */
            {
                const pdf_fragment *f = &w->fragments[kid->index];
                TRY(literal(w, "<< /Type /OBJR /Pg "));
                TRY(pdf_reference(w, w->page_object_base + v->lines[f->line].page * 3));
                TRY(literal(w, "/Obj "));
                TRY(pdf_reference(w, w->annotation_base + kid->index));
                TRY(literal(w, ">> "));
            }
        }
        TRY(literal(w, "] >>\nendobj\n"));
    }
    return LITRYN_OK;
}

/* A name object: anything but PDF's regular characters as #XX. */
static litryn_result pdf_name(writer *w, const char *name)
{
    TRY(literal(w, "/"));
    for (const unsigned char *at = (const unsigned char *)name; *at; ++at)
    {
        const bool regular = *at > 32 && *at < 127 && !strchr("#()<>[]{}/%", *at);
        if (regular)
        {
            TRY(append(w, (const char *)at, 1));
        }
        else
        {
            TRY(literal(w, "#"));
            TRY(pdf_hex(w, *at, 2));
        }
    }
    return LITRYN_OK;
}

/* A URI action's string is 7-bit ASCII (ISO 32000-1 12.6.4.7): the rest is percent-encoded, and the
 * whole written as hex, which needs no further escape. An action is only ever URI or GoTo. */
static litryn_result pdf_uri(writer *w, const unsigned char *uri, size_t length)
{
    static const char digits[] = "0123456789ABCDEF";
    TRY(literal(w, "<"));
    for (size_t i = 0; i < length; ++i)
    {
        if (uri[i] <= 0x20 || uri[i] >= 0x7f)
        {
            TRY(pdf_hex(w, '%', 2));
            TRY(pdf_hex(w, (litryn_u32)digits[uri[i] >> 4], 2));
            TRY(pdf_hex(w, (litryn_u32)digits[uri[i] & 15u], 2));
        }
        else
        {
            TRY(pdf_hex(w, uri[i], 2));
        }
    }
    return literal(w, ">");
}

static litryn_result pdf_destination_objects(writer *w, const litryn_text_display_view *v,
                                             size_t *offsets, size_t page_base)
{
    TRY(pdf_object(w, offsets, w->destinations_object));
    TRY(literal(w, "<< "));
    const litryn_text_svg_structure *q = w->structure;
    for (size_t i = 0; q && i < q->destination_count; ++i)
    {
        const litryn_text_svg_destination *d = &q->destinations[i];
        double at[2];
        size_t page = d->page;
        if (d->line != SIZE_MAX)
        {
            const litryn_glyph_geometry_line *line = &v->lines[d->line];
            pdf_user_point(w, v, d->line, (double)line->inline_origin / 4294967296.0,
                           (double)line->block_start / 4294967296.0, at);
            page = line->page;
        }
        else if (page < v->page_count)
        {
            /* A page, whole, or a frame's top left on it (LANGUAGE §12). */
            at[0] = (double)d->left / 4294967296.0 * 72;
            at[1] = ((double)v->page_boxes[page].paper_height - (double)d->top) / 4294967296.0 * 72;
        }
        else
        {
            continue;
        }
        TRY(pdf_name(w, d->name));
        TRY(literal(w, " ["));
        TRY(pdf_reference(w, page_base + page * 3));
        if (d->line == SIZE_MAX && d->fit)
        {
            TRY(literal(w, " /Fit] "));
            continue;
        }
        TRY(literal(w, " /XYZ "));
        TRY(pdf_numbers(w, at, 2));
        TRY(literal(w, "null] "));
    }
    return literal(w, ">>\nendobj\n");
}

/* PDF bookmarks (LANGUAGE §7): each heading read in the structure tree, in reading order, at
 * the start of the first line it is read on, titled with its plain text. A heading nests under the
 * nearest one before it of a lower level, whatever levels lie between; every item is open. A
 * heading that is never read (overset, non-printing, hidden) is a null object. */
static size_t pdf_mark_of(const writer *w, size_t tag)
{
    size_t lo = 0;
    size_t hi = w->mark_count;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (w->marks[mid].tag < tag)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo < w->mark_count && w->marks[lo].tag == tag ? lo : SIZE_MAX;
}

static litryn_result pdf_outline_objects(writer *w, const litryn_text_display_view *v,
                                         size_t *offsets)
{
    const litryn_text_svg_structure *q = w->structure;
    size_t stack[8];
    size_t depth = 0;
    size_t first = SIZE_MAX;
    size_t last = SIZE_MAX;
    for (size_t k = 0; k < w->mark_count; ++k)
    {
        pdf_mark *m = &w->marks[k];
        const unsigned level = q->tags[m->tag].level;
        while (depth && q->tags[w->marks[stack[depth - 1]].tag].level >= level)
        {
            --depth;
        }
        m->parent = depth ? stack[depth - 1] : SIZE_MAX;
        size_t *before = m->parent == SIZE_MAX ? &last : &w->marks[m->parent].last;
        if (*before == SIZE_MAX)
        {
            *(m->parent == SIZE_MAX ? &first : &w->marks[m->parent].first) = k;
        }
        else
        {
            w->marks[*before].next = k;
            m->previous = *before;
        }
        *before = k;
        for (size_t up = m->parent; up != SIZE_MAX; up = w->marks[up].parent)
        {
            ++w->marks[up].descendants;
        }
        if (depth == sizeof(stack) / sizeof(stack[0]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Levels are 1 to 6. */
        }
        stack[depth++] = k;
    }
    TRY(pdf_object(w, offsets, w->outline_object));
    TRY(literal(w, "<< /Type /Outlines /First "));
    TRY(pdf_reference(w, w->outline_object + 1 + first));
    TRY(literal(w, "/Last "));
    TRY(pdf_reference(w, w->outline_object + 1 + last));
    TRY(literal(w, "/Count "));
    TRY(integer(w, w->mark_count));
    TRY(literal(w, " >>\nendobj\n"));
    for (size_t k = 0; k < w->mark_count; ++k)
    {
        const pdf_mark *m = &w->marks[k];
        TRY(pdf_object(w, offsets, w->outline_object + 1 + k));
        const litryn_text_svg_tag *tag = &q->tags[m->tag];
        TRY(literal(w, "<< /Title "));
        TRY(pdf_text_string(w, tag->title, tag->title_length));
        TRY(literal(w, " /Parent "));
        TRY(pdf_reference(w, w->outline_object + (m->parent == SIZE_MAX ? 0 : 1 + m->parent)));
        const char *const keys[4] = {"/Prev ", "/Next ", "/First ", "/Last "};
        const size_t links[4] = {m->previous, m->next, m->first, m->last};
        for (size_t i = 0; i < 4; ++i)
        {
            if (links[i] != SIZE_MAX)
            {
                TRY(literal(w, keys[i]));
                TRY(pdf_reference(w, w->outline_object + 1 + links[i]));
            }
        }
        if (m->descendants)
        {
            TRY(literal(w, "/Count "));
            TRY(integer(w, m->descendants));
            TRY(literal(w, " "));
        }
        const litryn_glyph_geometry_line *line = &v->lines[m->line];
        double at[2];
        pdf_user_point(w, v, m->line, (double)line->inline_origin / 4294967296.0,
                       (double)line->block_start / 4294967296.0, at);
        TRY(literal(w, "/Dest ["));
        TRY(pdf_reference(w, w->page_object_base + line->page * 3));
        TRY(literal(w, " /XYZ "));
        TRY(pdf_numbers(w, at, 2));
        TRY(literal(w, "null] >>\nendobj\n"));
    }
    return LITRYN_OK;
}

/* Each Formula's MathML (LANGUAGE §12) as its associated file: a file specification marked a
 * supplement and the MathML as an embedded file of type application/mathml+xml; a formula with no
 * element in the tree (overset, non-printing, hidden) leaves two null objects. */
static litryn_result pdf_mathml_objects(writer *w, size_t *offsets)
{
    const litryn_text_svg_structure *q = w->structure;
    size_t k = 0;
    for (size_t t = 0; t < q->tag_count; ++t)
    {
        const litryn_text_svg_tag *tag = &q->tags[t];
        if (tag->role != LITRYN_TEXT_SVG_ROLE_FORMULA || !tag->mathml_length)
        {
            continue;
        }
        const size_t id = w->mathml_object + 2 * k++;
        TRY(pdf_object(w, offsets, id));
        if (!w->tag_used[t])
        {
            TRY(literal(w, "null\nendobj\n"));
            TRY(pdf_object(w, offsets, id + 1));
            TRY(literal(w, "null\nendobj\n"));
            continue;
        }
        char name[48];
        snprintf(name, sizeof(name), "(formula-%zu.mml)", k);
        TRY(literal(w, "<< /Type /Filespec /F "));
        TRY(literal(w, name));
        TRY(literal(w, " /UF "));
        TRY(literal(w, name));
        TRY(literal(w, " /Desc (MathML) /AFRelationship /Supplement /EF << /F "));
        TRY(pdf_reference(w, id + 1));
        TRY(literal(w, "/UF "));
        TRY(pdf_reference(w, id + 1));
        TRY(literal(w, ">> >>\nendobj\n"));
        TRY(pdf_object(w, offsets, id + 1));
        TRY(literal(w, "<< /Type /EmbeddedFile /Subtype "));
        TRY(pdf_name(w, "application/mathml+xml"));
        TRY(literal(w, " "));
        TRY(pdf_generated(w, offsets, 0, (const unsigned char *)tag->mathml, tag->mathml_length));
    }
    return LITRYN_OK;
}

/* Whether a line's clusters stand by more than one map (text bent onto a path), not one block
 * (upright, or a turned table cell's). */
static bool pdf_line_bent(const litryn_text_display_view *v, size_t line)
{
    const litryn_glyph_geometry_line *l = &v->lines[line];
    bool first = true;
    litryn_glyph_turn a;
    int64_t origin[2] = {0, 0};
    for (size_t c = l->first_cluster; c < l->first_cluster + l->cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = cluster_on(v, l->page, c);
        litryn_glyph_turn t;
        int64_t at[2];
        if (!litryn_text_display_cluster_turn(&v->page_records[l->page], &cluster, &t))
        {
            continue;
        }
        if (litryn_turn_point(t.axes, t.place, t.anchor, 0, 0, at) != LITRYN_OK)
        {
            return true;
        }
        if (first)
        {
            a = t;
            origin[0] = at[0];
            origin[1] = at[1];
            first = false;
        }
        else if (memcmp(t.axes, a.axes, sizeof(a.axes)) || at[0] != origin[0] || at[1] != origin[1])
        {
            return true;
        }
    }
    return false;
}

/* A link fragment on a bent line: each of its clusters' boxes (its extent and the line's box),
 * turned as the cluster stands, in page points; `rect` grows to bound them, and with `write` their
 * corners are written as QuadPoints' numbers. */
static litryn_result pdf_bent_quads(writer *w, const litryn_text_display_view *v,
                                    const pdf_fragment *f, double rect[4], bool write)
{
    const litryn_glyph_geometry_line *l = &v->lines[f->line];
    for (size_t c = l->first_cluster; c < l->first_cluster + l->cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = cluster_on(v, l->page, c);
        const litryn_layout_unit a = cluster.geometry.inline_start, b = cluster.geometry.inline_end;
        const litryn_layout_unit left = a < b ? a : b, right = a < b ? b : a;
        litryn_glyph_turn t;
        if (w->text_codes[c] == UINT32_MAX || left < f->left || right > f->right ||
            w->order[f->line].repeated ||
            pdf_link_at(w, w->order[f->line].display, cluster.logical_start) != f->link ||
            !litryn_text_display_cluster_turn(&v->page_records[l->page], &cluster, &t))
        {
            continue;
        }
        const litryn_layout_unit xs[2] = {left, right};
        const litryn_layout_unit ys[2] = {l->block_start, l->block_end};
        double corners[4][2];
        for (unsigned k = 0; k < 4; ++k)
        {
            litryn_layout_unit at[2];
            TRY(litryn_turn_point(t.axes, t.place, t.anchor, xs[k & 1u], ys[k >> 1], at));
            pdf_user_point(w, v, f->line, (double)at[0] / 4294967296.0,
                           (double)at[1] / 4294967296.0, corners[k]);
            rect[0] = corners[k][0] < rect[0] ? corners[k][0] : rect[0];
            rect[1] = corners[k][1] < rect[1] ? corners[k][1] : rect[1];
            rect[2] = corners[k][0] > rect[2] ? corners[k][0] : rect[2];
            rect[3] = corners[k][1] > rect[3] ? corners[k][1] : rect[3];
        }
        if (write)
        {
            TRY(pdf_numbers(w, &corners[0][0], 8));
            TRY(literal(w, " "));
        }
    }
    return LITRYN_OK;
}

/* One annotation over a fragment's extent and its line's box. Rect is the axis-aligned bound; a
 * frame under a turn also gets the real corners in QuadPoints, for readers that honour them, and
 * a link on text bent onto a path one quad for each of its clusters, standing as it does. */
static litryn_result pdf_annotation_objects(writer *w, const litryn_text_display_view *v,
                                            size_t *offsets)
{
    for (size_t i = 0; i < w->fragment_count; ++i)
    {
        if (w->pdfx)
        {
            /* PDF/X-4 admits no annotation on the page but a trap network's or a printer's mark
             * (ISO 15930-7), so links write none: their numbers stay, as nothing. */
            TRY(pdf_object(w, offsets, w->annotation_base + i));
            TRY(literal(w, "null\nendobj\n"));
            continue;
        }
        const pdf_fragment *f = &w->fragments[i];
        const litryn_glyph_geometry_line *line = &v->lines[f->line];
        const litryn_text_svg_link *link = &w->structure->links[f->link];
        /* Its extent and its line's box, turned with a turned cell's text. */
        const litryn_layout_unit xs[2] = {f->left, f->right};
        const litryn_layout_unit ys[2] = {line->block_start, line->block_end};
        double corners[4][2];
        for (unsigned k = 0; k < 4; ++k)
        {
            litryn_layout_unit at[2] = {xs[k & 1u], ys[k >> 1]};
            if (f->turned)
            {
                TRY(litryn_turn_point(f->turn.axes, f->turn.place, f->turn.anchor, xs[k & 1u],
                                      ys[k >> 1], at));
            }
            pdf_user_point(w, v, f->line, (double)at[0] / 4294967296.0,
                           (double)at[1] / 4294967296.0, corners[k]);
        }
        double rect[4] = {corners[0][0], corners[0][1], corners[0][0], corners[0][1]};
        const bool bent = f->turned && pdf_line_bent(v, f->line);
        if (bent)
        {
            rect[0] = rect[1] = INFINITY;
            rect[2] = rect[3] = -INFINITY;
            TRY(pdf_bent_quads(w, v, f, rect, false));
            if (!(rect[0] <= rect[2]))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        for (size_t k = 1; k < 4 && !bent; ++k)
        {
            rect[0] = corners[k][0] < rect[0] ? corners[k][0] : rect[0];
            rect[1] = corners[k][1] < rect[1] ? corners[k][1] : rect[1];
            rect[2] = corners[k][0] > rect[2] ? corners[k][0] : rect[2];
            rect[3] = corners[k][1] > rect[3] ? corners[k][1] : rect[3];
        }
        TRY(pdf_object(w, offsets, w->annotation_base + i));
        TRY(literal(w, "<< /Type /Annot /Subtype /Link /Border [0 0 0] /F 4 "));
        if (link->tag != SIZE_MAX)
        {
            TRY(literal(w, "/StructParent "));
            TRY(integer(w, v->page_count + w->form_count + i));
            TRY(literal(w, " "));
        }
        TRY(literal(w, "/Contents "));
        if (link->destination)
        {
            TRY(pdf_text_string(w, (const unsigned char *)link->destination,
                                strlen(link->destination)));
        }
        else
        {
            TRY(pdf_uri(w, link->uri, link->uri_length));
        }
        TRY(literal(w, " /Rect ["));
        TRY(pdf_numbers(w, rect, 4));
        TRY(literal(w, "] "));
        if (bent)
        {
            TRY(literal(w, "/QuadPoints ["));
            TRY(pdf_bent_quads(w, v, f, rect, true));
            TRY(literal(w, "] "));
        }
        else if (w->line_scope[f->line] != SIZE_MAX)
        {
            TRY(literal(w, "/QuadPoints ["));
            TRY(pdf_numbers(w, &corners[0][0], 8));
            TRY(literal(w, "] "));
        }
        if (link->destination)
        {
            TRY(literal(w, "/A << /S /GoTo /D "));
            TRY(pdf_name(w, link->destination));
        }
        else
        {
            TRY(literal(w, "/A << /S /URI /URI "));
            TRY(pdf_uri(w, link->uri, link->uri_length));
        }
        TRY(literal(w, " >> >>\nendobj\n"));
    }
    return LITRYN_OK;
}

/* An exact PDF number: billionths written as a decimal, trailing zeros dropped. */
static litryn_result pdf_nano(writer *w, int64_t value)
{
    const litryn_u64 magnitude = value < 0 ? (litryn_u64)0 - (litryn_u64)value : (litryn_u64)value;
    const litryn_u64 unit = (litryn_u64)LITRYN_PDF_UNIT;
    char text[48];
    int n = snprintf(text, sizeof(text), "%s%" PRIu64, value < 0 ? "-" : "", magnitude / unit);
    if (magnitude % unit)
    {
        n += snprintf(text + n, sizeof(text) - (size_t)n, ".%09" PRIu64, magnitude % unit);
        while (text[n - 1] == '0')
        {
            --n;
        }
    }
    return append(w, text, pdf_short(text, (size_t)n));
}

/* A part of a placed page's text, each reference to a copied object renumbered from `first`. */
static litryn_result pdf_part(writer *w, const litryn_pdf_page *p, litryn_pdf_part part,
                              size_t first)
{
    size_t at = part.start;
    for (size_t k = 0; k < part.patch_count; ++k)
    {
        const litryn_pdf_patch *x = &p->patches[part.first_patch + k];
        TRY(append(w, (const char *)p->text + at, x->at - at));
        if (x->object == SIZE_MAX)
        {
            TRY(literal(w, "null"));
        }
        else
        {
            TRY(pdf_reference(w, first + x->object));
        }
        at = x->at + x->length;
    }
    return append(w, (const char *)p->text + at, part.start + part.length - at);
}

/* A placed page as a form XObject at `id` (its length at id + 1, then two nulls): its box as the
 * form's box, its rotation as the matrix taking that box to the upright rectangle from the
 * origin, its resources, group and contents; then the objects they reach, from `first`. */
static litryn_result pdf_form(writer *w, size_t *offsets, size_t id, const litryn_pdf_page *p,
                              size_t first)
{
    TRY(pdf_object(w, offsets, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Form /BBox ["));
    for (size_t k = 0; k < 4; ++k)
    {
        TRY(pdf_nano(w, p->box[k]));
        TRY(literal(w, k < 3 ? " " : "] /Matrix ["));
    }
    const int64_t *b = p->box;
    const int64_t one = LITRYN_PDF_UNIT;
    const int64_t matrices[4][6] = {{one, 0, 0, one, -b[0], -b[1]},
                                    {0, -one, one, 0, -b[1], b[2]},
                                    {-one, 0, 0, -one, b[2], b[3]},
                                    {0, one, -one, 0, b[3], -b[0]}};
    for (size_t k = 0; k < 6; ++k)
    {
        TRY(pdf_nano(w, matrices[p->rotate / 90][k]));
        TRY(literal(w, k < 5 ? " " : "] /Resources "));
    }
    TRY(p->resources.length ? pdf_part(w, p, p->resources, first) : literal(w, "<< >>"));
    static const char *const keys[3] = {" /Group ", " /Filter ", " /DecodeParms "};
    const litryn_pdf_part parts[3] = {p->group, p->filter, p->parms};
    for (size_t k = 0; k < 3; ++k)
    {
        if (parts[k].length)
        {
            TRY(literal(w, keys[k]));
            TRY(pdf_part(w, p, parts[k], first));
        }
    }
    TRY(literal(w, " /Length "));
    TRY(pdf_reference(w, id + 1));
    TRY(literal(w, ">>\nstream\n"));
    const size_t start = w->bytes.length;
    TRY(append(w, (const char *)p->content, p->content_length));
    TRY(pdf_stream_end(w, offsets, id + 1, start));
    for (size_t k = 2; k < 4; ++k)
    {
        TRY(pdf_object(w, offsets, id + k));
        TRY(literal(w, "null\nendobj\n"));
    }
    for (size_t k = 0; k < p->object_count; ++k)
    {
        const litryn_pdf_object *o = &p->objects[k];
        TRY(pdf_object(w, offsets, first + k));
        TRY(pdf_part(w, p, o->head, first));
        if (o->stream)
        {
            TRY(literal(w, "\nstream\n"));
            TRY(append(w, (const char *)o->data, o->data_length));
            TRY(literal(w, "\nendstream"));
        }
        TRY(literal(w, "\nendobj\n"));
    }
    return LITRYN_OK;
}

/* PDF/X-4 (OUTPUT "PDF/X-4"). */

static uint32_t icc_word(const unsigned char *b)
{
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

bool litryn_text_svg_pdfx_profile(const unsigned char *profile, size_t length)
{
    /* Its header's size is the file's, `acsp`, an output device class, CMYK data and a version
     * X-4 takes. */
    return profile && length >= 132 && icc_word(profile) == length &&
           !memcmp(profile + 36, "acsp", 4) && !memcmp(profile + 12, "prtr", 4) &&
           !memcmp(profile + 16, "CMYK", 4) && litryn_icc_version_pdfx(icc_word(profile + 8));
}

bool litryn_text_svg_pdfx_image(const litryn_text_svg_image *image)
{
    return image->colour.space != LITRYN_IMAGE_ICC ||
           litryn_icc_version_pdfx(image->colour.profile_version);
}

bool litryn_text_svg_pdfx_text(const unsigned char *text, size_t length)
{
    for (size_t i = 0; i < length;)
    {
        const unsigned char b = text[i];
        litryn_u32 c = b;
        size_t n = 1;
        if (b >= 0x80)
        {
            n = b >= 0xF0 && b <= 0xF4 ? 4 : b >= 0xE0 ? 3 : b >= 0xC2 && b < 0xE0 ? 2 : 0;
            if (!n || n > length - i)
            {
                return false;
            }
            c = b & (0x7Fu >> n);
            for (size_t k = 1; k < n; ++k)
            {
                if ((text[i + k] & 0xC0) != 0x80)
                {
                    return false;
                }
                c = c << 6 | (text[i + k] & 0x3Fu);
            }
            /* Shortest form, no surrogate, nothing past U+10FFFF. */
            if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10FFFF)) ||
                (c >= 0xD800 && c <= 0xDFFF))
            {
                return false;
            }
        }
        if ((c < 0x20 && c != 0x9 && c != 0xA && c != 0xD) || c == 0xFFFE || c == 0xFFFF)
        {
            return false;
        }
        i += n;
    }
    return true;
}

/* The profile's description for the output intent's /Info: a v2 `desc` tag's ASCII or a v4
 * `mluc` tag's first record, its printable ASCII characters, at most 64; else "Custom". */
static litryn_result pdf_intent_info(writer *w)
{
    const unsigned char *p = w->inks->cmyk_profile;
    const size_t size = w->inks->cmyk_profile_length;
    char text[65];
    size_t n = 0;
    const uint32_t count = icc_word(p + 128);
    for (uint32_t t = 0; t < count && t < (size - 132) / 12 && !n; ++t)
    {
        const unsigned char *row = p + 132 + 12 * (size_t)t;
        const uint32_t at = icc_word(row + 4);
        const uint32_t length = icc_word(row + 8);
        if (memcmp(row, "desc", 4) || at > size || length > size - at || length < 12)
        {
            continue;
        }
        const unsigned char *tag = p + at;
        size_t from = 0, characters = 0, step = 1;
        if (!memcmp(tag, "desc", 4))
        {
            from = 12;
            characters = icc_word(tag + 8);
        }
        else if (!memcmp(tag, "mluc", 4) && length >= 28 && icc_word(tag + 8) &&
                 icc_word(tag + 12) == 12 && icc_word(tag + 24) < length)
        {
            /* UTF-16BE: the low byte of each unit, kept where the high byte is zero. */
            from = icc_word(tag + 24) + 1;
            characters = icc_word(tag + 20) / 2;
            step = 2;
        }
        for (size_t k = 0; k < characters && from + k * step < length && n < 64; ++k)
        {
            const unsigned char c = tag[from + k * step];
            if (step == 2 && tag[from + k * step - 1])
            {
                continue;
            }
            if (c >= 0x20 && c < 0x7F && c != '(' && c != ')' && c != '\\')
            {
                text[n++] = (char)c;
            }
        }
    }
    while (n && text[n - 1] == ' ')
    {
        --n;
    }
    TRY(literal(w, "/Info ("));
    TRY(n ? append(w, text, n) : literal(w, "Custom"));
    return literal(w, ") ");
}

/* A time as PDF's date, D:YYYYMMDDHHmmSSZ, or as XMP's, YYYY-MM-DDTHH:mm:SSZ (proleptic Gregorian,
 * UTC; days from 1970 to a civil date by Hinnant's algorithm). */
static litryn_result pdf_date(writer *w, int64_t time, bool xmp)
{
    const int64_t days = time / 86400;
    const int64_t second = time % 86400;
    const int64_t z = days + 719468;
    const int64_t era = z / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2);
    char text[32];
    const int n = snprintf(text, sizeof(text),
                           xmp ? "%04d-%02d-%02dT%02d:%02d:%02dZ" : "D:%04d%02d%02d%02d%02d%02dZ",
                           (int)year, (int)month, (int)day, (int)(second / 3600),
                           (int)(second / 60 % 60), (int)(second % 60));
    return n > 0 && (size_t)n < sizeof(text) ? append(w, text, (size_t)n) : LITRYN_ERROR_LIMIT;
}

/* Text in XML: &, < and > escaped (the caller checked it with litryn_text_svg_pdfx_text). */
static litryn_result xml_text(writer *w, const unsigned char *text, size_t length)
{
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        const char *escape = text[i] == '&'   ? "&amp;"
                             : text[i] == '<' ? "&lt;"
                             : text[i] == '>' ? "&gt;"
                                              : NULL;
        if (escape)
        {
            TRY(append(w, (const char *)text + from, i - from));
            TRY(literal(w, escape));
            from = i + 1;
        }
    }
    return append(w, (const char *)text + from, length - from);
}

/* A digest's first 16 bytes as an RFC 4122 name-based UUID (version 5's layout, SHA-256's bits). */
static litryn_result xml_uuid(writer *w, const unsigned char digest[32])
{
    static const char hex[] = "0123456789abcdef";
    unsigned char u[16];
    memcpy(u, digest, 16);
    u[6] = (unsigned char)((u[6] & 0x0F) | 0x50);
    u[8] = (unsigned char)((u[8] & 0x3F) | 0x80);
    TRY(literal(w, "uuid:"));
    for (size_t i = 0; i < 16; ++i)
    {
        const char pair[2] = {hex[u[i] >> 4], hex[u[i] & 15]};
        TRY(append(w, pair, 2));
        TRY(i == 3 || i == 5 || i == 7 || i == 9 ? literal(w, "-") : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The XMP metadata X-4 requires (ISO 15930-7; ISO 16684-1): the identity as the Info dictionary
 * has it, the dates, the producer, Trapped, the document's and instance's identifier (from the
 * digest of every byte written before it), VersionID and RenditionClass, and GTS_PDFXVersion. */
static litryn_result pdf_metadata(writer *w, size_t *offsets, const unsigned char digest[32])
{
    const litryn_text_svg_pdfx *x = w->pdfx;
    TRY(pdf_object(w, offsets, w->metadata_object));
    TRY(literal(w, "<< /Type /Metadata /Subtype /XML /Length "));
    TRY(pdf_reference(w, w->metadata_object + 1));
    TRY(literal(w, ">>\nstream\n"));
    const size_t start = w->bytes.length;
    TRY(literal(w, "<?xpacket begin=\"\357\273\277\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
                   "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
                   "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
                   "<rdf:Description rdf:about=\"\"\n"
                   " xmlns:dc=\"http://purl.org/dc/elements/1.1/\"\n"
                   " xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\"\n"
                   " xmlns:xmpMM=\"http://ns.adobe.com/xap/1.0/mm/\"\n"
                   " xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\"\n"
                   " xmlns:pdfxid=\"http://www.npes.org/pdfx/ns/id/\">\n"
                   "<dc:format>application/pdf</dc:format>\n"
                   "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">"));
    TRY(xml_text(w, x->identity[0], x->identity_length[0]));
    TRY(literal(w, "</rdf:li></rdf:Alt></dc:title>\n"));
    if (x->identity_length[1])
    {
        TRY(literal(w, "<dc:creator><rdf:Seq><rdf:li>"));
        TRY(xml_text(w, x->identity[1], x->identity_length[1]));
        TRY(literal(w, "</rdf:li></rdf:Seq></dc:creator>\n"));
    }
    if (x->identity_length[2])
    {
        TRY(literal(w, "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">"));
        TRY(xml_text(w, x->identity[2], x->identity_length[2]));
        TRY(literal(w, "</rdf:li></rdf:Alt></dc:description>\n"));
    }
    if (x->identity_length[3])
    {
        TRY(literal(w, "<pdf:Keywords>"));
        TRY(xml_text(w, x->identity[3], x->identity_length[3]));
        TRY(literal(w, "</pdf:Keywords>\n"));
    }
    static const char *const dates[3] = {"CreateDate", "ModifyDate", "MetadataDate"};
    for (size_t i = 0; i < 3; ++i)
    {
        TRY(literal(w, "<xmp:"));
        TRY(literal(w, dates[i]));
        TRY(literal(w, ">"));
        TRY(pdf_date(w, x->time, true));
        TRY(literal(w, "</xmp:"));
        TRY(literal(w, dates[i]));
        TRY(literal(w, ">\n"));
    }
    TRY(literal(w, "<xmp:CreatorTool>Litryn</xmp:CreatorTool>\n"
                   "<pdf:Producer>Litryn</pdf:Producer>\n"
                   "<pdf:Trapped>False</pdf:Trapped>\n"
                   "<xmpMM:DocumentID>"));
    TRY(xml_uuid(w, digest));
    TRY(literal(w, "</xmpMM:DocumentID>\n<xmpMM:InstanceID>"));
    TRY(xml_uuid(w, digest));
    TRY(literal(w, "</xmpMM:InstanceID>\n"
                   "<xmpMM:VersionID>1</xmpMM:VersionID>\n"
                   "<xmpMM:RenditionClass>default</xmpMM:RenditionClass>\n"
                   "<pdfxid:GTS_PDFXVersion>PDF/X-4</pdfxid:GTS_PDFXVersion>\n"
                   "</rdf:Description>\n</rdf:RDF>\n</x:xmpmeta>\n<?xpacket end=\"w\"?>"));
    return pdf_stream_end(w, offsets, w->metadata_object + 1, start);
}

/* What PDF/X-4 writes after every other object: the sRGB profile, the metadata, then the file
 * identifier's 16 bytes in *id. */
static litryn_result pdf_x4_objects(writer *w, size_t *offsets, unsigned char id[16])
{
    TRY(pdf_object(w, offsets, w->srgb_object));
    TRY(literal(w, "<< /N 3 "));
    TRY(pdf_generated(w, offsets, 0, litryn_srgb_profile, sizeof(litryn_srgb_profile)));
    unsigned char digest[32];
    TRY(litryn_resource_digest(w->bytes.data, w->bytes.length, digest));
    memcpy(id, digest, 16);
    return pdf_metadata(w, offsets, digest);
}

/* An effect's raster at object `id`, its length at id + 1, its soft mask at id + 2 and that one's
 * length at id + 3, from its PNG alone, nothing decoded. The mask is the PNG's own zlib stream,
 * whose rows read as grey are the pixels' alpha (litryn_effect_pixels_paint). The image is the
 * paint alone, one pixel of its three samples in the image's space (DeviceRGB, PDF/X-4's sRGB):
 * an image and its soft mask each fill the unit square whatever their sizes (PDF 32000-1 11.6.5.3),
 * so a reader paints that one colour under the mask's alpha, the decoded pixels exactly. It is not
 * smoothed (one pixel is the same colour either way), unfiltered (three bytes) and every effect
 * image has its mask, an opaque one too (it paints the same). */
static litryn_result pdf_effect_image(writer *w, size_t *offsets, size_t id,
                                      const litryn_text_svg_image *im, size_t profile)
{
    const litryn_effect_pixels png = {.png = (unsigned char *)im->encoded, .png_bytes = im->bytes};
    unsigned rgb[3];
    litryn_png_look look;
    TRY(litryn_effect_pixels_paint(&png, im->width, im->height, rgb));
    TRY(litryn_png_look_read(im->encoded, im->bytes, &look));
    const char paint[3] = {(char)rgb[0], (char)rgb[1], (char)rgb[2]};
    TRY(pdf_object(w, offsets, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace "));
    TRY(pdf_image_space(w, &im->colour, false, profile));
    TRY(literal(w, " /BitsPerComponent 8 /SMask "));
    TRY(pdf_reference(w, id + 2));
    TRY(literal(w, "/Length "));
    TRY(pdf_reference(w, id + 1));
    TRY(literal(w, ">>\nstream\n"));
    size_t start = w->bytes.length;
    TRY(append(w, paint, sizeof(paint)));
    TRY(pdf_stream_end(w, offsets, id + 1, start));
    TRY(pdf_object(w, offsets, id + 2));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
    TRY(integer(w, im->width));
    TRY(literal(w, " /Height "));
    TRY(integer(w, im->height));
    TRY(literal(w, " /ColorSpace /DeviceGray /BitsPerComponent 8"));
    TRY(pdf_flate_parameters(w, 1, 8, im->width));
    TRY(literal(w, pdf_interpolate(w, true)));
    TRY(pdf_reference(w, id + 3));
    TRY(literal(w, ">>\nstream\n"));
    start = w->bytes.length;
    TRY(litryn_png_data_each(im->encoded, im->bytes, &look, pdf_sink, w));
    return pdf_stream_end(w, offsets, id + 3, start);
}

/* pdf_form_objects's writing, each form's box in `boxes`. */
static litryn_result pdf_form_write(writer *w, const litryn_text_display_view *v, size_t *offsets,
                                    const double *boxes)
{
    size_t scan = 0; /* Forms are numbered in stream order: the record each one is. */
    for (size_t i = 0; i < w->form_count; ++i)
    {
        while (scan < w->graphic_count && w->graphics[scan].op != LITRYN_TEXT_SVG_MASK_OPEN &&
               !(w->graphics[scan].op == LITRYN_TEXT_SVG_OPEN &&
                 scope_group(&w->graphics[scan].scope)))
        {
            ++scan;
        }
        const bool inked = scan < w->graphic_count &&
                           w->graphics[scan].op == LITRYN_TEXT_SVG_OPEN &&
                           w->graphics[scan].scope.ink_group;
        ++scan;
        const size_t id = w->form_base + i * 2;
        TRY(pdf_object(w, offsets, id));
        TRY(literal(w, "<< /Type /XObject /Subtype /Form /FormType 1 "));
        TRY(pdf_bbox(w, &boxes[i * 4], 0, 1000));
        TRY(literal(w, "/Group << /S /Transparency /I true "));
        if (!inked)
        {
            TRY(literal(w, "/CS "));
            TRY(literal(w, pdf_blend_space(w)));
            TRY(literal(w, " "));
        }
        TRY(literal(w, ">> /Resources 3 0 R "));
        if (w->form_mcids[i])
        {
            TRY(literal(w, "/StructParents "));
            TRY(integer(w, v->page_count + i));
            TRY(literal(w, " "));
        }
        TRY(pdf_generated(w, offsets, id + 1, w->forms[i].data, w->forms[i].length));
    }
    return LITRYN_OK;
}

/* The transparency groups' and masks' forms, each with its box (scope_regions). */
static litryn_result pdf_form_objects(writer *w, const litryn_text_display_view *v, size_t *offsets)
{
    if (!w->form_count)
    {
        return LITRYN_OK;
    }
    const size_t most = page_masks(w->graphics, w->graphic_count);
    if (w->form_count > SIZE_MAX / (4 * sizeof(double)) || most > SIZE_MAX / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_allocator allocator = w->bytes.allocator;
    double *boxes = NULL;
    size_t *masks = NULL;
    TRY(litryn_allocate(allocator, w->form_count * 4 * sizeof(double), _Alignof(double),
                        (void **)&boxes));
    litryn_result r =
        most ? litryn_allocate(allocator, most * sizeof(size_t), _Alignof(size_t), (void **)&masks)
             : LITRYN_OK;
    r = r == LITRYN_OK ? scope_regions(w, v, 0, w->graphic_count, masks, boxes, w->form_count) : r;
    r = r == LITRYN_OK ? pdf_form_write(w, v, offsets, boxes) : r;
    if (masks)
    {
        litryn_deallocate(allocator, masks, most * sizeof(size_t), _Alignof(size_t));
    }
    litryn_deallocate(allocator, boxes, w->form_count * 4 * sizeof(double), _Alignof(double));
    return r;
}

static litryn_result pdf_content(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                 hb_draw_funcs_t *draw, entry *entries, size_t slots,
                                 const litryn_text_svg_page_extent *bleed, size_t *offsets,
                                 size_t objects, size_t glyph_count)
{
    const size_t image_base = 4 + glyph_count * 2;
    const size_t page_base = image_base + w->graphic_count * 4;
    /* PDF/X-4 is based on PDF 1.6 (ISO 15930-7). */
    TRY(literal(w, w->pdfx ? "%PDF-1.6\n%\342\343\317\323\n" : "%PDF-1.7\n%\342\343\317\323\n"));
    TRY(pdf_object(w, offsets, 1));
    TRY(literal(w, "<< /Type /Catalog /Pages 2 0 R /Dests "));
    TRY(pdf_reference(w, w->destinations_object));
    bool properties = false; /* Structure elements with user properties (PDF 32000-1 14.7.1). */
    for (size_t t = 0; w->structure && t < w->structure->tag_count; ++t)
    {
        properties |= w->structure->tags[t].continues;
    }
    TRY(literal(w, properties ? "/MarkInfo << /Marked true /UserProperties true >> /StructTreeRoot "
                              : "/MarkInfo << /Marked true >> /StructTreeRoot "));
    TRY(pdf_reference(w, w->struct_root));
    if (w->structure && w->structure->identity_length[0])
    {
        TRY(literal(w, "/ViewerPreferences << /DisplayDocTitle true >> "));
    }
    if (w->structure && w->structure->page_label_count)
    {
        TRY(page_labels(w, w->structure->page_labels, w->structure->page_label_count));
    }
    if (w->outline_object)
    {
        TRY(literal(w, "/Outlines "));
        TRY(pdf_reference(w, w->outline_object));
    }
    if (w->profile_object)
    {
        /* The CMYK profile (LANGUAGE §5) characterises DeviceCMYK: the output intent. */
        TRY(literal(w, "/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX "
                       "/OutputConditionIdentifier (Custom) /DestOutputProfile "));
        TRY(pdf_reference(w, w->profile_object));
        TRY(w->pdfx ? pdf_intent_info(w) : LITRYN_OK);
        TRY(literal(w, ">>] "));
    }
    if (w->pdfx)
    {
        TRY(literal(w, "/Metadata "));
        TRY(pdf_reference(w, w->metadata_object));
    }
    if (w->structure && w->structure->language)
    {
        TRY(literal(w, "/Lang "));
        TRY(pdf_language(w, w->structure->language, w->structure->language_length));
    }
    TRY(literal(w, ">>\nendobj\n"));
    w->page_object_base = page_base;
    TRY(pdf_object(w, offsets, 2));
    TRY(literal(w, "<< /Type /Pages /Count "));
    TRY(integer(w, v->page_count));
    TRY(literal(w, " /Kids ["));
    for (size_t p = 0; p < v->page_count; ++p)
    {
        TRY(pdf_reference(w, page_base + p * 3));
    }
    TRY(literal(w, "] >>\nendobj\n"));
    TRY(pdf_object(w, offsets, 3));
    w->form_base = page_base + v->page_count * 3;
    TRY(literal(w, "<< "));
    if (w->form_count || w->overprints)
    {
        /* Overprinting paint's state (LANGUAGE §5), then groups' opacity and masks. */
        TRY(literal(w, "/ExtGState << "));
        TRY(literal(w,
                    w->overprints ? "/ov << /Type /ExtGState /OP true /op true /OPM 1 >> " : ""));
        TRY(w->form_count ? pdf_scope_resources(w, w->graphics, w->graphic_count) : LITRYN_OK);
        TRY(literal(w, ">> "));
    }
    TRY(pdf_color_spaces(w));
    TRY(literal(w, "/XObject << "));
    for (size_t i = 0; i < w->form_count; ++i)
    {
        TRY(literal(w, "/f"));
        TRY(integer(w, i));
        TRY(literal(w, " "));
        TRY(pdf_reference(w, w->form_base + i * 2));
    }
    for (size_t i = 0; i < glyph_count; ++i)
    {
        TRY(literal(w, "/g"));
        TRY(integer(w, i));
        TRY(literal(w, " "));
        TRY(pdf_reference(w, 4 + i * 2));
    }
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        if (gradient_stroke(&w->graphics[i]))
        {
            TRY(literal(w, "/s"));
            TRY(integer(w, i));
            TRY(literal(w, " "));
            TRY(pdf_reference(w, image_base + i * 4));
        }
        if (!w->graphics[i].image.encoded || w->graphics[i].image.format == LITRYN_TEXT_SVG_DRAWING)
        {
            continue;
        }
        TRY(literal(w, "/im"));
        TRY(integer(w, i));
        TRY(literal(w, " "));
        TRY(pdf_reference(w, image_base + w->image_first[i] * 4));
    }
    TRY(literal(w, ">> "));
    /* Gradient fills: one shading for each, named by its graphic. */
    bool shaded = false;
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_graphic *g = &w->graphics[i];
        if (g->op == LITRYN_TEXT_SVG_PAINT && g->gradient.count && !g->line && !g->outlined &&
            !g->image.encoded)
        {
            TRY(literal(w, shaded ? "" : "/Shading << "));
            shaded = true;
            TRY(pdf_shading(w, g, i));
        }
    }
    for (size_t k = 0; k < w->text_shade_count; ++k)
    {
        /* Gradient text's shades (LANGUAGE §5), each gradient and frame box once. */
        TRY(literal(w, shaded ? "/tg" : "/Shading << /tg"));
        shaded = true;
        TRY(integer(w, k));
        TRY(literal(w, " "));
        TRY(pdf_shading_dictionary(w, &w->text_shades[k].g));
    }
    TRY(literal(w, shaded ? ">> " : ""));
    if (w->text_entry_count)
    {
        TRY(literal(w, "/Font << "));
        for (size_t font = 0; font * PDF_TEXT_CODES < w->text_entry_count; ++font)
        {
            TRY(literal(w, "/T"));
            TRY(integer(w, font));
            TRY(literal(w, " "));
            TRY(pdf_reference(w, w->text_font_base + font * 3));
        }
        TRY(literal(w, ">> "));
    }
    TRY(literal(w, ">>\nendobj\n"));
    size_t draw_page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &draw_page, i, 1);
        const litryn_text_draw drawn = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw *d = &drawn;
        entry *e = &entries[slot(entries, slots, d->geometry.face.value, d->geometry.glyph)];
        const size_t id = 4 + e->id * 2;
        if (offsets[id])
        {
            continue;
        }
        /* The outline in font units, its form's box the outline's control box and an em around
         * it (pdf_bbox). */
        TRY(pdf_body_begin(w));
        const size_t before = w->work.segments;
        bool empty = false;
        TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                       d->geometry.glyph, &empty));
        litryn_result opened = LITRYN_OK;
        bound_begin(w);
        const bool ok =
            draw_face_glyph(fonts, d->geometry.face.value, d->geometry.glyph, draw, w, &opened);
        w->bounding = false;
        TRY(opened);
        if (w->status != LITRYN_OK)
        {
            return w->status;
        }
        if (w->draw_budget < 0)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (!ok || (before == w->work.segments && !empty))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* An empty glyph's form paints nothing and holds nothing: a fill with no path is no
         * operation, yet pdf.js zoomed in then drops the paint after it up to the next Q. */
        if (before == w->work.segments)
        {
            ++w->work.empty_outlines;
        }
        else
        {
            TRY(literal(w, "f\n"));
        }
        TRY(pdf_body_hold(w));
        TRY(pdf_object(w, offsets, id));
        TRY(literal(w, "<< /Type /XObject /Subtype /Form /FormType 1 "));
        TRY(pdf_bbox(w, w->bounds,
                     hb_face_get_upem(
                         hb_font_get_face(fonts[litryn_font_face_id(d->geometry.face.value) - 1])),
                     1));
        TRY(literal(w, "/Resources << >> "));
        TRY(pdf_generated(w, offsets, id + 1, w->body.data, w->body.length));
    }
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        const size_t id = image_base + i * 4;
        if (gradient_stroke(&w->graphics[i]))
        {
            TRY(pdf_stroke_form(w, offsets, id, &w->graphics[i]));
            continue;
        }
        if (!im->encoded || im->format == LITRYN_TEXT_SVG_DRAWING || w->image_first[i] != i)
        {
            /* Fixed indexing keeps image IDs independent of traversal branches; a use of an
             * image written earlier names that one's objects. */
            for (size_t k = 0; k < 4; ++k)
            {
                TRY(pdf_object(w, offsets, id + k));
                TRY(literal(w, "null\nendobj\n"));
            }
            continue;
        }
        if (im->format == LITRYN_TEXT_SVG_PDF)
        {
            const size_t k = placed_index(w, i);
            if (k == SIZE_MAX)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            TRY(pdf_form(w, offsets, id, &w->placed[k], w->placed_first[k]));
            continue;
        }
        if (im->format == LITRYN_TEXT_SVG_JPEG)
        {
            /* The file's exact bytes, decoded by the reader (no soft mask: a JPEG is opaque). */
            static const char *const spaces[] = {"", " /ColorSpace /DeviceGray", "", "",
                                                 " /ColorSpace /DeviceCMYK"};
            TRY(pdf_object(w, offsets, id));
            TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
            TRY(integer(w, im->width));
            TRY(literal(w, " /Height "));
            TRY(integer(w, im->height));
            if (im->colour.space == LITRYN_IMAGE_ICC)
            {
                /* The profile's stream in the two objects a JPEG leaves free. */
                TRY(literal(w, " /ColorSpace [/ICCBased "));
                TRY(pdf_reference(w, id + 2));
                TRY(literal(w, "]"));
            }
            else if (im->components == 3)
            {
                TRY(literal(w, " /ColorSpace "));
                TRY(pdf_rgb_space(w));
            }
            else
            {
                TRY(literal(w, spaces[im->components]));
            }
            if (im->components == 4 && im->inverted)
            {
                TRY(literal(w, " /Decode [1 0 1 0 1 0 1 0]"));
            }
            if (im->components == 3 && im->rgb)
            {
                /* A reader transforms three components unless told; an Adobe marker agrees. */
                TRY(literal(w, " /DecodeParms << /ColorTransform 0 >>"));
            }
            TRY(literal(w, " /BitsPerComponent 8 /Filter /DCTDecode /Interpolate false /Length "));
            TRY(pdf_reference(w, id + 1));
            TRY(literal(w, ">>\nstream\n"));
            const size_t start = w->bytes.length;
            TRY(append(w, (const char *)im->encoded, im->bytes));
            TRY(pdf_stream_end(w, offsets, id + 1, start));
            if (im->colour.space == LITRYN_IMAGE_ICC)
            {
                TRY(pdf_image_profile(w, offsets, id + 2, im));
                continue;
            }
            for (size_t k = 2; k < 4; ++k)
            {
                TRY(pdf_object(w, offsets, id + k));
                TRY(literal(w, "null\nendobj\n"));
            }
            continue;
        }
        if (im->format == LITRYN_TEXT_SVG_TIFF)
        {
            size_t profile = 0;
            if (im->colour.space == LITRYN_IMAGE_ICC)
            {
                profile = w->image_profile_base + 2 * w->image_profile_next++;
                TRY(pdf_image_profile(w, offsets, profile, im));
            }
            TRY(pdf_tiff(w, offsets, id, im, profile));
            continue;
        }
        /* A PNG, or an effect's raster: its own zlib stream when its rows can be shown as they
         * are stored, else its decoded pixels compressed, with a soft mask only when a pixel is
         * not opaque. Its ICC profile in the range kept for them; grey one channel. */
        litryn_png_look look;
        const bool direct = png_direct(im, &look);
        const bool grey = look.depth && (look.colour_type == 0 || look.colour_type == 4);
        size_t profile = 0;
        if (im->colour.space == LITRYN_IMAGE_ICC)
        {
            profile = w->image_profile_base + 2 * w->image_profile_next++;
            TRY(pdf_image_profile(w, offsets, profile, im));
        }
        if (im->interpolate)
        {
            TRY(pdf_effect_image(w, offsets, id, im, profile));
            continue;
        }
        bool opaque = true;
        for (size_t pixel = 3; !direct && opaque && pixel < im->pixel_bytes; pixel += 4)
        {
            opaque = im->rgba[pixel] == 255;
        }
        const size_t colours = direct ? (look.colour_type == 2 ? 3 : 1) : grey ? 1 : 3;
        const unsigned depth = direct ? look.depth : 8;
        TRY(pdf_object(w, offsets, id));
        TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
        TRY(integer(w, im->width));
        TRY(literal(w, " /Height "));
        TRY(integer(w, im->height));
        TRY(literal(w, " /ColorSpace "));
        if (direct && look.colour_type == 3)
        {
            /* Indices past the palette are black, as libpng decodes them: the palette is
             * filled out to every index the depth gives. */
            TRY(literal(w, "[/Indexed "));
            TRY(pdf_image_space(w, &im->colour, false, profile));
            TRY(literal(w, " "));
            TRY(integer(w, (1u << depth) - 1));
            TRY(literal(w, " <"));
            static const char hex[] = "0123456789abcdef";
            for (size_t k = 0; k < (size_t)3 << depth; ++k)
            {
                const unsigned char sample =
                    k < (size_t)look.palette_entries * 3 ? im->encoded[look.palette + k] : 0;
                const char pair[2] = {hex[sample >> 4], hex[sample & 15]};
                TRY(append(w, pair, 2));
            }
            TRY(literal(w, ">]"));
        }
        else
        {
            TRY(pdf_image_space(w, &im->colour, colours == 1, profile));
        }
        TRY(literal(w, " /BitsPerComponent "));
        TRY(integer(w, depth));
        TRY(pdf_flate_parameters(w, colours, depth, im->width));
        TRY(literal(w, pdf_interpolate(w, im->interpolate)));
        TRY(pdf_reference(w, id + 1));
        if (!opaque)
        {
            TRY(literal(w, "/SMask "));
            TRY(pdf_reference(w, id + 2));
        }
        TRY(literal(w, ">>\nstream\n"));
        size_t start = w->bytes.length;
        TRY(direct ? litryn_png_data_each(im->encoded, im->bytes, &look, pdf_sink, w)
                   : pdf_plane(w, im, colours, false, NULL));
        TRY(pdf_stream_end(w, offsets, id + 1, start));
        if (opaque)
        {
            for (size_t k = 2; k < 4; ++k)
            {
                TRY(pdf_object(w, offsets, id + k));
                TRY(literal(w, "null\nendobj\n"));
            }
            continue;
        }
        TRY(pdf_object(w, offsets, id + 2));
        TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
        TRY(integer(w, im->width));
        TRY(literal(w, " /Height "));
        TRY(integer(w, im->height));
        TRY(literal(w, " /ColorSpace /DeviceGray /BitsPerComponent 8"));
        TRY(pdf_flate_parameters(w, 1, 8, im->width));
        TRY(literal(w, pdf_interpolate(w, im->interpolate)));
        TRY(pdf_reference(w, id + 3));
        TRY(literal(w, ">>\nstream\n"));
        start = w->bytes.length;
        TRY(pdf_plane(w, im, 1, true, NULL));
        TRY(pdf_stream_end(w, offsets, id + 3, start));
    }
    size_t next_graphic = 0;
    size_t next_rule = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const litryn_page_box *box = &v->page_boxes[p];
        const double width = (double)box->paper_width / 4294967296.0 * 72;
        const double height = (double)box->paper_height / 4294967296.0 * 72;
        /* Lower left and upper right, y up: the left and bottom edges, then the right and top. */
        double reach[2][4];
        for (size_t k = 0; k < 4; ++k)
        {
            reach[0][k] = (double)bleed[p].media[k] / 4294967296.0 * 72;
            reach[1][k] = (double)bleed[p].bleed[k] / 4294967296.0 * 72;
        }
        const double trim[] = {0, 0, width, height};
        const double media[] = {-reach[0][3], -reach[0][2], width + reach[0][1],
                                height + reach[0][0]};
        const double bled[] = {-reach[1][3], -reach[1][2], width + reach[1][1],
                               height + reach[1][0]};
        const size_t id = page_base + p * 3;
        TRY(pdf_object(w, offsets, id));
        TRY(literal(w, "<< /Type /Page /Parent 2 0 R /Resources 3 0 R /StructParents "));
        TRY(integer(w, p));
        TRY(literal(w, " /MediaBox ["));
        TRY(pdf_numbers(w, media, 4));
        TRY(literal(w, "] /CropBox ["));
        TRY(pdf_numbers(w, media, 4));
        TRY(literal(w, "] /BleedBox ["));
        TRY(pdf_numbers(w, bled, 4));
        TRY(literal(w, "] /TrimBox ["));
        TRY(pdf_numbers(w, trim, 4));
        TRY(literal(w, "] /Contents "));
        TRY(pdf_reference(w, id + 1));
        /* A page that blends is itself a transparency group, in the blend space. */
        bool blends = false;
        for (size_t k = next_graphic; k < w->graphic_count && w->graphics[k].page == p; ++k)
        {
            blends =
                blends || (w->graphics[k].op == LITRYN_TEXT_SVG_OPEN && w->graphics[k].scope.blend);
        }
        if (blends)
        {
            TRY(literal(w, " /Group << /S /Transparency /CS "));
            TRY(literal(w, pdf_blend_space(w)));
            TRY(literal(w, " >>"));
        }
        if (w->page_fragments[p] != w->page_fragments[p + 1] && !w->pdfx)
        {
            TRY(literal(w, "/Annots ["));
            for (size_t a = w->page_fragments[p]; a < w->page_fragments[p + 1]; ++a)
            {
                TRY(pdf_reference(w, w->annotation_base + a));
            }
            TRY(literal(w, "] /Tabs /S "));
        }
        TRY(literal(w, ">>\nendobj\n"));
        TRY(pdf_object(w, offsets, id + 1));
        TRY(literal(w, "<< "));
        TRY(pdf_body_begin(w));
        TRY(literal(w, "q 72 0 0 -72 0 "));
        TRY(number(w, height));
        TRY(literal(w, " cm\n"));
        if (blends)
        {
            /* The white paper SVG paints, painted here too: blending over an empty page then sees
             * the same backdrop in every reader, rather than a transparent one in some;
             * in a CMYK blend space it is no ink. */
            TRY(literal(w, w->profile_object ? "0 0 0 0 k 0 0 " : "1 1 1 rg 0 0 "));
            TRY(number(w, width / 72));
            TRY(literal(w, " "));
            TRY(number(w, height / 72));
            TRY(literal(w, " re f\n"));
        }
        TRY(pdf_color(w, 0, &black_ink, false));
        w->mask_ordinal = 0;
        w->page_mcid = 0;
        w->current_page = p;
        w->page_items[p] = w->item_count;
        const litryn_glyph_geometry_page *page = &v->pages[p];
        bool overprinting = false;
        for (size_t i = page->first_glyph; i < page->first_glyph + page->glyph_count; ++i)
        {
            const litryn_text_draw drawn = draw_on(v, p, i);
            const litryn_text_draw *d = &drawn;
            const litryn_text_draw_style st = style_on(v, p, d->style);
            while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p &&
                   w->graphics[next_graphic].before_line <= d->geometry.line)
            {
                TRY(pdf_graphic(w, &w->graphics[next_graphic], next_graphic));
                ++next_graphic;
            }
            /* The outlines are what shows; the text layer is what the line says. */
            if (i == page->first_glyph || draw_on(v, p, i - 1).geometry.line != d->geometry.line)
            {
                TRY(literal(w, "/Artifact BMC\n"));
            }
            /* Text in the built-in black overprints (LANGUAGE §5): a run of such glyphs in
             * one line shares a state, closed before the line's rules. */
            const bool overprint = text_overprints(st.color, &st.ink);
            if (overprint != overprinting)
            {
                TRY(literal(w, overprint ? "q /ov gs\n" : "Q\n"));
                overprinting = overprint;
            }
            double transform[6];
            TRY(litryn_text_svg_transform(d, &st, transform));
            bool inked = true;
            if (st.gradient)
            {
                TRY(glyph_inked(fonts, d, &inked));
            }
            if (st.gradient && inked)
            {
                /* Gradient text (LANGUAGE §5): its outline in page coordinates clips its
                 * shade, which `sh` paints in the space a filled shape's does, any group's
                 * transform included. */
                size_t k = 0;
                TRY(text_shade_find(w, v, st.gradient, d->geometry.line, &k));
                TRY(literal(w, "q "));
                TRY(glyph_stroke_path(w, fonts, draw, d, transform));
                TRY(literal(w, "W n /tg"));
                TRY(integer(w, k));
                TRY(literal(w, " sh Q\n"));
            }
            else if (!st.gradient)
            {
                TRY(literal(w, "q "));
                TRY(pdf_fill(w, st.color, &st.ink));
                TRY(pdf_numbers(w, transform, 6));
                TRY(literal(w, "cm /g"));
                TRY(integer(
                    w,
                    entries[slot(entries, slots, d->geometry.face.value, d->geometry.glyph)].id));
                TRY(literal(w, " Do Q\n"));
            }
            bool stroked = false;
            TRY(glyph_stroked(fonts, d, &st, &stroked));
            if (stroked)
            {
                /* Its text-stroke over its fill (LANGUAGE §5), overprinting as its ink says. */
                const bool over = text_overprints(st.stroke_color, &st.stroke_ink);
                if (over != overprinting)
                {
                    TRY(literal(w, over ? "q /ov gs\n" : "Q\n"));
                    overprinting = over;
                }
                TRY(literal(w, "q "));
                TRY(pdf_color(w, st.stroke_color, &st.stroke_ink, true));
                TRY(glyph_stroke_path(w, fonts, draw, d, transform));
                TRY(pdf_text_stroke(w, &st));
            }
            ++w->work.glyphs;
            if (i + 1 == page->first_glyph + page->glyph_count ||
                draw_on(v, p, i + 1).geometry.line != d->geometry.line)
            {
                TRY(literal(w, overprinting ? "Q\n" : ""));
                overprinting = false;
                TRY(rules_through(w, v, fonts, p, d->geometry.line, &next_rule));
                TRY(literal(w, "EMC\n"));
            }
        }
        TRY(rules_through(w, v, fonts, p, SIZE_MAX, &next_rule));
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
        {
            TRY(pdf_graphic(w, &w->graphics[next_graphic], next_graphic));
            ++next_graphic;
        }
        TRY(pdf_page_text(w, v, p));
        TRY(literal(w, "Q\n"));
        TRY(pdf_body_end(w, offsets, id + 2));
    }
    TRY(pdf_form_objects(w, v, offsets));
    TRY(pdf_text_objects(w, offsets));
    TRY(pdf_destination_objects(w, v, offsets, page_base));
    TRY(pdf_annotation_objects(w, v, offsets));
    w->page_items[v->page_count] = w->item_count;
    TRY(pdf_structure_objects(w, v, offsets));
    if (w->info_object)
    {
        static const char *const keys[4] = {"/Title ", "/Author ", "/Subject ", "/Keywords "};
        const unsigned char *const *identity = w->pdfx ? w->pdfx->identity : w->structure->identity;
        const size_t *lengths = w->pdfx ? w->pdfx->identity_length : w->structure->identity_length;
        TRY(pdf_object(w, offsets, w->info_object));
        TRY(literal(w, "<< "));
        for (size_t i = 0; i < 4; ++i)
        {
            if (lengths[i])
            {
                TRY(literal(w, keys[i]));
                TRY(pdf_text_string(w, identity[i], lengths[i]));
                TRY(literal(w, " "));
            }
        }
        if (w->pdfx)
        {
            /* What X-4 identifies itself by (ISO 15930-7): its version, not trapped, and when. */
            TRY(literal(w, "/Creator (Litryn) /Producer (Litryn) /CreationDate ("));
            TRY(pdf_date(w, w->pdfx->time, false));
            TRY(literal(w, ") /ModDate ("));
            TRY(pdf_date(w, w->pdfx->time, false));
            TRY(literal(w, ") /Trapped /False /GTS_PDFXVersion (PDF/X-4) "));
        }
        TRY(literal(w, ">>\nendobj\n"));
    }
    if (w->profile_object)
    {
        /* The profile's bytes as they are: an ICC stream of four components. */
        TRY(pdf_object(w, offsets, w->profile_object));
        TRY(literal(w, "<< /N 4 /Alternate /DeviceCMYK "));
        TRY(pdf_generated(w, offsets, w->profile_object + 1, w->inks->cmyk_profile,
                          w->inks->cmyk_profile_length));
    }
    if (w->outline_object)
    {
        TRY(pdf_outline_objects(w, v, offsets));
    }
    if (w->mathml_object)
    {
        TRY(pdf_mathml_objects(w, offsets));
    }
    unsigned char file_id[16];
    if (w->pdfx)
    {
        TRY(pdf_x4_objects(w, offsets, file_id));
    }
    const size_t xref = w->bytes.length;
    TRY(literal(w, "xref\n0 "));
    TRY(integer(w, objects + 1));
    TRY(literal(w, "\n0000000000 65535 f \n"));
    for (size_t i = 1; i <= objects; ++i)
    {
        if (!offsets[i])
        {
            return LITRYN_ERROR_LIMIT;
        }
        /* snprintf reports the complete width: n != 20 also rejects offsets
         * exceeding ten digits, without an always-false 32-bit comparison. */
        char row[21];
        const int n =
            snprintf(row, sizeof(row), "%010" PRIu64 " 00000 n \n", (litryn_u64)offsets[i]);
        if (n != 20)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(append(w, row, 20));
    }
    TRY(literal(w, "trailer\n<< /Size "));
    TRY(integer(w, objects + 1));
    TRY(literal(w, " /Root 1 0 R"));
    if (w->info_object)
    {
        TRY(literal(w, " /Info "));
        TRY(pdf_reference(w, w->info_object));
    }
    if (w->pdfx)
    {
        /* The file identifier X-4 requires: the digest of what precedes its metadata, twice. */
        static const char hex[] = "0123456789abcdef";
        char text[32];
        for (size_t i = 0; i < 16; ++i)
        {
            text[2 * i] = hex[file_id[i] >> 4];
            text[2 * i + 1] = hex[file_id[i] & 15];
        }
        TRY(literal(w, "/ID [<")); /* After the /Info reference and its space. */
        TRY(append(w, text, 32));
        TRY(literal(w, "> <"));
        TRY(append(w, text, 32));
        TRY(literal(w, ">]"));
    }
    TRY(literal(w, " >>\nstartxref\n"));
    TRY(integer(w, xref));
    return literal(w, "\n%%EOF\n");
}

static size_t placed_held(const litryn_pdf_page *p)
{
    return p->text_capacity + p->content_capacity + p->object_capacity * sizeof(litryn_pdf_object) +
           p->patch_capacity * sizeof(litryn_pdf_patch);
}

static void pdf_placed_release(writer *w)
{
    for (size_t k = 0; k < w->placed_count; ++k)
    {
        litryn_pdf_page_release(w->bytes.allocator, &w->placed[k]);
    }
    if (w->placed_capacity)
    {
        litryn_deallocate(w->bytes.allocator, w->placed,
                          w->placed_capacity * sizeof(litryn_pdf_page), _Alignof(litryn_pdf_page));
        litryn_deallocate(w->bytes.allocator, w->placed_graphic,
                          w->placed_capacity * 2 * sizeof(size_t), _Alignof(size_t));
    }
    w->temporary_bytes -= w->placed_bytes;
    w->placed = NULL;
    w->placed_graphic = w->placed_first = NULL;
    w->placed_count = w->placed_capacity = w->placed_bytes = 0;
}

static bool image_same(const litryn_text_svg_image *a, const litryn_text_svg_image *b)
{
    return a->format == b->format && a->interpolate == b->interpolate && a->bytes == b->bytes &&
           !memcmp(a->digest, b->digest, sizeof(a->digest)) && a->pdf_page == b->pdf_page &&
           a->pdf_box == b->pdf_box;
}

/* Each graphic's first graphic showing the same image (writer.image_first), found by a table
 * keyed by the image's digest: one image XObject however often it is placed. */
static litryn_result pdf_image_index(writer *w)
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

static void pdf_image_index_release(writer *w)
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

/* Every placed PDF page read again for output, its objects packaged (pdf.h), within the storage
 * the writer has left. The graph read the same page and admitted it. */
static litryn_result pdf_placed_read(writer *w)
{
    size_t count = 0;
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        count += w->graphics[i].image.encoded &&
                 w->graphics[i].image.format == LITRYN_TEXT_SVG_PDF && w->image_first[i] == i;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    const size_t each = sizeof(litryn_pdf_page) + 2 * sizeof(size_t);
    if (count > (w->limits.storage_bytes - w->temporary_bytes) / each)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, count * sizeof(litryn_pdf_page),
                        _Alignof(litryn_pdf_page), (void **)&w->placed));
    const litryn_result made = litryn_allocate(w->bytes.allocator, count * 2 * sizeof(size_t),
                                               _Alignof(size_t), (void **)&w->placed_graphic);
    if (made != LITRYN_OK)
    {
        litryn_deallocate(w->bytes.allocator, w->placed, count * sizeof(litryn_pdf_page),
                          _Alignof(litryn_pdf_page));
        w->placed = NULL;
        return made;
    }
    w->placed_first = w->placed_graphic + count;
    w->placed_capacity = count;
    w->placed_bytes = count * each;
    w->temporary_bytes += w->placed_bytes;
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        if (!im->encoded || im->format != LITRYN_TEXT_SVG_PDF || w->image_first[i] != i)
        {
            continue;
        }
        litryn_pdf_refusal why;
        litryn_pdf_page *p = &w->placed[w->placed_count];
        TRY(litryn_pdf_page_read(w->bytes.allocator, im->encoded, im->bytes, im->pdf_page,
                                 (litryn_pdf_box)im->pdf_box,
                                 w->limits.storage_bytes - w->temporary_bytes, true, p, &why));
        w->placed_graphic[w->placed_count++] = i;
        w->placed_bytes += placed_held(p);
        w->temporary_bytes += placed_held(p);
        if (w->temporary_bytes > w->work.peak_bytes)
        {
            w->work.peak_bytes = w->temporary_bytes;
        }
    }
    return LITRYN_OK;
}

static litryn_result emit_pdf_planned(writer *w, const litryn_text_display_view *v,
                                      hb_font_t **fonts, hb_draw_funcs_t *draw, entry *entries,
                                      size_t slots, const litryn_text_svg_page_extent *bleed);

static litryn_result emit_pdf_body(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw, entry *entries, size_t slots,
                                   const litryn_text_svg_page_extent *bleed)
{
    if (!bleed || !v->page_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t p = 0; p < v->page_count; ++p)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            if (bleed[p].bleed[k] < 0 || bleed[p].media[k] < bleed[p].bleed[k])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    size_t draw_page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &draw_page, i, 1);
        const litryn_text_draw drawn = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw *d = &drawn;
        entry *e = &entries[slot(entries, slots, d->geometry.face.value, d->geometry.glyph)];
        if (e->face)
        {
            continue;
        }
        if (w->work.outlines == w->limits.outlines)
        {
            return LITRYN_ERROR_LIMIT;
        }
        *e = (entry){d->geometry.face.value, d->geometry.glyph, w->work.outlines++};
    }
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        if (!im->encoded)
        {
            continue;
        }
        if (im->format == LITRYN_TEXT_SVG_DRAWING ? false
            : im->format == LITRYN_TEXT_SVG_PDF   ? !im->pdf_page
            : im->format == LITRYN_TEXT_SVG_JPEG
                ? !im->width || !im->height ||
                      (im->components != 1 && im->components != 3 && im->components != 4)
            : im->format == LITRYN_TEXT_SVG_TIFF
                ? !tiff_record(im, &(litryn_tiff_header){0})
                : !im->width || !im->height || im->height > SIZE_MAX / 4 / im->width ||
                      (im->interpolate
                           ? litryn_effect_pixels_paint(
                                 &(litryn_effect_pixels){.png = (unsigned char *)im->encoded,
                                                         .png_bytes = im->bytes},
                                 im->width, im->height, (unsigned[3]){0}) != LITRYN_OK
                       : !im->rgba ? !png_direct(im, &(litryn_png_look){0})
                                   : im->pixel_bytes != (size_t)im->width * im->height * 4))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    litryn_result planned = pdf_image_index(w);
    planned = planned == LITRYN_OK ? pdf_placed_read(w) : planned;
    if (planned == LITRYN_OK)
    {
        planned = emit_pdf_planned(w, v, fonts, draw, entries, slots, bleed);
    }
    pdf_placed_release(w);
    pdf_image_index_release(w);
    return planned;
}

static litryn_result emit_pdf_planned(writer *w, const litryn_text_display_view *v,
                                      hb_font_t **fonts, hb_draw_funcs_t *draw, entry *entries,
                                      size_t slots, const litryn_text_svg_page_extent *bleed)
{
    if (w->work.outlines > (SIZE_MAX - 4 - w->graphic_count * 4 - v->page_count * 3) / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->form_count = scope_forms(w->graphics, w->graphic_count);
    TRY(pdf_text_index(w, v));
    const size_t text_fonts = (w->text_entry_count + PDF_TEXT_CODES - 1) / PDF_TEXT_CODES;
    const size_t painted =
        3 + w->work.outlines * 2 + w->graphic_count * 4 + v->page_count * 3 + w->form_count * 2;
    TRY(pdf_plan(w, v));
    TRY(pdf_plan_links(w, v));
    const size_t text_objects = painted + (text_fonts ? 2 + text_fonts * 3 : 0);
    w->text_procedure = painted + 1;
    w->text_font_base = painted + 3;
    w->destinations_object = text_objects + 1;
    w->annotation_base = text_objects + 2;
    w->struct_root = w->annotation_base + w->fragment_count;
    size_t objects =
        text_objects + 1 + w->fragment_count + 3 + (w->structure ? w->structure->tag_count : 0);
    /* The document's identity, when it has one, is the last object; PDF/X-4 always has one. */
    w->info_object = w->pdfx ? objects + 1 : 0;
    for (size_t i = 0; w->structure && i < 4; ++i)
    {
        w->info_object = w->structure->identity_length[i] ? objects + 1 : w->info_object;
    }
    objects += w->info_object ? 1 : 0;
    /* The CMYK profile (LANGUAGE §5), when the document has one, after it. */
    w->profile_object = w->inks && w->inks->cmyk_profile ? objects + 1 : 0;
    objects += w->profile_object ? 2 : 0;
    /* The PNGs' and TIFFs' ICC profiles, two objects each, after it (JPEGs' sit in their own
     * objects). */
    size_t png_profiles = 0;
    for (size_t i = 0; i < w->graphic_count; ++i)
    {
        const litryn_text_svg_image *im = &w->graphics[i].image;
        png_profiles += !gradient_stroke(&w->graphics[i]) && im->encoded &&
                        (im->format == LITRYN_TEXT_SVG_PNG || im->format == LITRYN_TEXT_SVG_TIFF) &&
                        im->colour.space == LITRYN_IMAGE_ICC && w->image_first[i] == i;
    }
    if (png_profiles > (SIZE_MAX - 1 - objects) / 2)
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->image_profile_base = objects + 1;
    w->image_profile_next = 0;
    objects += png_profiles * 2;
    /* The objects placed pages reach, each page's in order, last. */
    for (size_t k = 0; k < w->placed_count; ++k)
    {
        if (w->placed[k].object_count > SIZE_MAX - 1 - objects)
        {
            return LITRYN_ERROR_LIMIT;
        }
        w->placed_first[k] = objects + 1;
        objects += w->placed[k].object_count;
    }
    /* Bookmarks (LANGUAGE §7), when a heading has a title, last of all. */
    w->outline_object = 0;
    if (w->mark_count)
    {
        if (w->mark_count > SIZE_MAX - 2 - objects)
        {
            return LITRYN_ERROR_LIMIT;
        }
        w->outline_object = objects + 1;
        objects += 1 + w->mark_count;
    }
    w->mathml_count = 0;
    w->mathml_object = 0;
    for (size_t t = 0; w->structure && !w->pdfx && t < w->structure->tag_count; ++t)
    {
        w->mathml_count += w->structure->tags[t].role == LITRYN_TEXT_SVG_ROLE_FORMULA &&
                           w->structure->tags[t].mathml_length;
    }
    if (w->mathml_count)
    {
        if (w->mathml_count > (SIZE_MAX - 1 - objects) / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        w->mathml_object = objects + 1;
        objects += 2 * w->mathml_count;
    }
    /* PDF/X-4: the sRGB profile, then the XMP metadata and its length, after everything. */
    w->srgb_object = w->metadata_object = 0;
    if (w->pdfx)
    {
        if (objects > SIZE_MAX - 4)
        {
            return LITRYN_ERROR_LIMIT;
        }
        w->srgb_object = objects + 1;
        w->metadata_object = objects + 2;
        objects += 3;
    }
    TRY(pdf_ink_use(w, v));
    if (objects + 1 > (w->limits.storage_bytes - w->temporary_bytes) / sizeof(size_t) ||
        w->form_count > (w->limits.storage_bytes - w->temporary_bytes) / sizeof(litryn_vector))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_vector *forms = NULL;
    const size_t forms_bytes = w->form_count * sizeof(litryn_vector);
    if (w->form_count)
    {
        TRY(litryn_allocate(w->bytes.allocator, forms_bytes, _Alignof(litryn_vector),
                            (void **)&forms));
        for (size_t i = 0; i < w->form_count; ++i)
        {
            forms[i] = (litryn_vector){0};
        }
        for (size_t i = 0; i < w->form_count; ++i)
        {
            const litryn_result initialized =
                litryn_vector_init(&forms[i], w->bytes.allocator, 1, 1);
            if (initialized != LITRYN_OK)
            {
                for (size_t done = 0; done < i; ++done)
                {
                    litryn_vector_destroy(&forms[done]);
                }
                litryn_deallocate(w->bytes.allocator, forms, forms_bytes, _Alignof(litryn_vector));
                return initialized;
            }
        }
    }
    w->forms = forms;
    w->temporary_bytes += forms_bytes;
    size_t *offsets = NULL;
    const size_t bytes = (objects + 1) * sizeof(size_t);
    const litryn_result offsets_allocated =
        litryn_allocate(w->bytes.allocator, bytes, _Alignof(size_t), (void **)&offsets);
    if (offsets_allocated != LITRYN_OK)
    {
        for (size_t i = 0; i < w->form_count; ++i)
        {
            litryn_vector_destroy(&forms[i]);
        }
        if (forms)
        {
            litryn_deallocate(w->bytes.allocator, forms, forms_bytes, _Alignof(litryn_vector));
        }
        w->forms = NULL;
        w->temporary_bytes -= forms_bytes;
        return offsets_allocated;
    }
    memset(offsets, 0, bytes);
    w->temporary_bytes += bytes;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    const litryn_result result =
        pdf_content(w, v, fonts, draw, entries, slots, bleed, offsets, objects, w->work.outlines);
    litryn_deallocate(w->bytes.allocator, offsets, bytes, _Alignof(size_t));
    w->temporary_bytes -= bytes;
    /* A failed form may still hold the writer's vector: restore it before anything is freed. */
    while (w->stream_depth)
    {
        pdf_pop_form(w);
    }
    for (size_t i = 0; forms && i < w->form_count; ++i)
    {
        w->temporary_bytes -= forms[i].capacity;
        litryn_vector_destroy(&forms[i]);
    }
    if (forms)
    {
        litryn_deallocate(w->bytes.allocator, forms, forms_bytes, _Alignof(litryn_vector));
    }
    w->forms = NULL;
    w->temporary_bytes -= forms_bytes;
    return result;
}

static litryn_result emit_pdf(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                              hb_draw_funcs_t *draw, entry *entries, size_t slots,
                              const litryn_text_svg_page_extent *bleed)
{
    litryn_result result = litryn_vector_init(&w->body, w->bytes.allocator, 1, 1);
    result =
        result == LITRYN_OK ? litryn_vector_init(&w->deflated, w->bytes.allocator, 1, 1) : result;
    result = result == LITRYN_OK ? emit_pdf_body(w, v, fonts, draw, entries, slots, bleed) : result;
    pdf_streams_release(w);
    pdf_text_release(w);
    return result;
}

/* An ink in range: a known space, shares at most one, Lab's a and b from -128 to 127. */
static bool ink_valid(const litryn_ink *ink)
{
    const litryn_u32 limit =
        ink->space == LITRYN_INK_LAB ? 2u * LITRYN_INK_LAB_OFFSET - 100u : LITRYN_INK_ONE;
    return ink->space <= LITRYN_INK_REGISTRATION && !ink->reserved &&
           ink->value[0] <= LITRYN_INK_ONE && ink->value[1] <= limit && ink->value[2] <= limit &&
           ink->value[3] <= LITRYN_INK_ONE && (ink->space == LITRYN_INK_SPOT || !ink->spot);
}

/* Internal paint projection only. A scene never becomes a render_frame or a
 * synthetic semantic/itemization owner. Both callers provide checked native draws. */
static litryn_result render_view(litryn_allocator a, const litryn_text_display_view *input,
                                 litryn_text_svg_limits limits, litryn_vector *out,
                                 litryn_text_svg_work *work, litryn_text_svg_observe_fn observe,
                                 void *observer, size_t staged_bytes,
                                 const litryn_text_svg_graphic *graphics, size_t graphic_count,
                                 const litryn_text_svg_page_extent *bleed, size_t proof_page,
                                 litryn_text_svg_paging *paging, const litryn_text_svg_line *order,
                                 const litryn_text_svg_structure *structure,
                                 const litryn_text_svg_inks *inks)
{
    const litryn_u64 segment_count = limits.segments;
    if (!out || !work || !limits.outlines || !limits.segments || segment_count > INT64_MAX ||
        !limits.output_bytes || !limits.faces || !limits.font_bytes || !limits.storage_bytes ||
        limits.provider_work <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_text_display_view v = *input;
    if (proof_page != SIZE_MAX &&
        (!bleed || proof_page >= v.page_count || bleed[proof_page].media[0] < 0 ||
         bleed[proof_page].media[1] < 0 || bleed[proof_page].media[2] < 0 ||
         bleed[proof_page].media[3] < 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* PDF/X-4 writes only what it can (litryn_text_svg_pdfx): the host's check said why first. */
    const litryn_text_svg_pdfx *pdfx = inks && bleed && proof_page == SIZE_MAX ? inks->pdfx : NULL;
    if (pdfx)
    {
        bool writable =
            litryn_text_svg_pdfx_profile(inks->cmyk_profile, inks->cmyk_profile_length) &&
            pdfx->identity_length[0] && pdfx->time >= 0 && pdfx->time <= INT64_C(253402300799);
        for (size_t i = 0; i < 4; ++i)
        {
            writable = writable && (!pdfx->identity_length[i] || pdfx->identity[i]) &&
                       litryn_text_svg_pdfx_text(pdfx->identity[i], pdfx->identity_length[i]);
        }
        for (size_t i = 0; writable && i < graphic_count; ++i)
        {
            writable = graphics[i].op != LITRYN_TEXT_SVG_PAINT || graphics[i].omitted ||
                       !graphics[i].image.encoded || litryn_text_svg_pdfx_image(&graphics[i].image);
        }
        /* PDF's page size limit, 14,400 units (200 inches) a side, bleed and slug included. */
        const litryn_layout_unit most = (litryn_layout_unit)200 << 32;
        for (size_t p = 0; writable && p < v.page_count; ++p)
        {
            writable =
                v.page_boxes[p].paper_width + bleed[p].media[1] + bleed[p].media[3] <= most &&
                v.page_boxes[p].paper_height + bleed[p].media[0] + bleed[p].media[2] <= most;
        }
        if (!writable)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* Any number of paint records (DEVELOPMENT "No artificial limits"); PDF object numbering takes
     * four per record. */
    if (graphic_count && !graphics)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (graphic_count > SIZE_MAX / 16)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t open_scopes = 0;
    size_t open_masks = 0;
    for (size_t i = 0; i < graphic_count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page >= v.page_count || g->before_line < v.pages[g->page].first_line ||
            g->before_line > v.pages[g->page].first_line + v.pages[g->page].line_count ||
            (i &&
             (g->page < graphics[i - 1].page ||
              (g->page == graphics[i - 1].page && g->before_line < graphics[i - 1].before_line))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (i && g->page != graphics[i - 1].page && (open_scopes || open_masks))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (g->op != LITRYN_TEXT_SVG_PAINT)
        {
            open_scopes += g->op == LITRYN_TEXT_SVG_OPEN;
            open_masks += g->op == LITRYN_TEXT_SVG_MASK_OPEN;
            if ((g->op == LITRYN_TEXT_SVG_CLOSE && !open_scopes) ||
                (g->op == LITRYN_TEXT_SVG_MASK_CLOSE && !open_masks))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            open_scopes -= g->op == LITRYN_TEXT_SVG_CLOSE;
            open_masks -= g->op == LITRYN_TEXT_SVG_MASK_CLOSE;
            if (g->op == LITRYN_TEXT_SVG_OPEN &&
                (g->scope.opacity < 0 || g->scope.opacity > LITRYN_AFFINE_ONE ||
                 g->scope.blend >= BLEND_MODES || (g->scope.isolated && !g->scope.clipped) ||
                 (g->scope.clip_count && !g->scope.clip) ||
                 (g->scope.clip_even_odd && !g->scope.clip_count)))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            continue;
        }
        /* A gradient fills a shape or paints a stroke or its arrowhead: two or more stops, each in
         * range and never going back. */
        const litryn_text_svg_gradient *gr = &g->gradient;
        bool gradient_valid = !gr->count || (gr->count >= 2 && gr->stops && !g->image.encoded &&
                                             gr->angle_denominator);
        /* An outline held here is a whole closed one; a stroked outline is a shape's or a path's,
         * stroked. */
        if (g->outline_count > LITRYN_TEXT_SVG_OUTLINE ||
            (g->outline_count &&
             (g->path || g->line || g->image.encoded || g->outline[0].verb != LITRYN_PATH_MOVE)) ||
            (g->outline_count &&
             (g->left >= g->right || g->top >= g->bottom || (!g->outlined && g->stroke))) ||
            (g->outlined && (!(g->path || g->outline_count) || g->stroke <= 0)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A stroke's line: a line's or a stroked outline's, aligned only on an outline, an even
         * number of positive dashes, and an aligned stroke's room within range. */
        bool line_valid =
            (!g->head || (g->outline_count && !g->outlined)) && g->cap <= 2 && g->join <= 2 &&
            g->align <= 2 && (!g->dash_count || g->dash) && !(g->dash_count & 1u) &&
            (g->line || g->outlined || (!g->cap && !g->join && !g->dash_count)) &&
            (g->outlined || !g->align) &&
            (!g->miter ||
             (g->outlined && g->miter >= LITRYN_AFFINE_ONE && g->miter <= INT64_C(1000) << 32)) &&
            !(g->even_odd && (g->outlined || g->line));
        for (size_t k = 0; line_valid && k < g->dash_count; ++k)
        {
            line_valid = g->dash[k] > 0;
        }
        if (line_valid && g->align)
        {
            const int64_t room = g->stroke <= INT64_MAX / 4 ? 4 * g->stroke : -1;
            line_valid = room > 0 && g->left >= INT64_MIN + room && g->top >= INT64_MIN + room &&
                         g->right <= INT64_MAX - room && g->bottom <= INT64_MAX - room;
        }
        if (!line_valid)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t k = 0; gradient_valid && k < gr->count; ++k)
        {
            /* One colour space for every stop, as a shading has. */
            const litryn_gradient_stop *stop = &gr->stops[k];
            gradient_valid = ink_valid(&stop->ink) && stop->ink.space == gr->stops[0].ink.space &&
                             stop->ink.spot == gr->stops[0].ink.spot && stop->at.denominator &&
                             !stop->at.negative && stop->at.numerator <= stop->at.denominator &&
                             stop->rgb <= 0xffffffu &&
                             (!k || gradient_at(gr, k - 1) <= gradient_at(gr, k));
        }
        if (!gradient_valid || !ink_valid(&g->ink) || g->rgb[0] > 255 || g->rgb[1] > 255 ||
            g->rgb[2] > 255 ||
            (g->path && (!g->path_count || g->line || (g->stroke && !g->outlined))) ||
            (!g->path && !g->outline_count && !g->image.encoded &&
             (g->line ? (g->stroke <= 0 || (g->left == g->right && g->top == g->bottom))
                      : (g->left >= g->right || g->top >= g->bottom || g->stroke != 0))))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_svg_image *im = &g->image;
        if (im->encoded)
        {
            if (g->line || !im->bytes || g->rgb[0] || g->rgb[1] || g->rgb[2] || g->path ||
                im->format > LITRYN_TEXT_SVG_DRAWING ||
                (im->format == LITRYN_TEXT_SVG_PDF) != (im->pdf_page != 0))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* A PDF's name is a project path's last segment: no byte the preview escapes. */
            const char *end = memchr(im->name, 0, sizeof(im->name));
            const size_t named = end ? (size_t)(end - im->name) : sizeof(im->name);
            for (size_t k = 0; im->format == LITRYN_TEXT_SVG_PDF && k <= named; ++k)
            {
                const char c = k < named ? im->name[k] : 0;
                if (named == sizeof(im->name) || !named || im->pdf_box > LITRYN_PDF_MEDIA ||
                    (k < named && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            for (size_t axis = 0; axis < 2; ++axis)
            {
                if (im->clip[axis] >= im->clip[axis + 2] || im->image[axis] > im->clip[axis] ||
                    im->image[axis + 2] < im->clip[axis + 2] ||
                    (im->image[axis] < 0 && im->image[axis + 2] > INT64_MAX + im->image[axis]))
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        else if (im->bytes)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (open_scopes || open_masks)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t faces = litryn_font_resources_count(v.resources);
    if (faces > limits.faces || faces > SIZE_MAX / sizeof(hb_font_t *))
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (v.rule_count && !v.rules)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < v.rule_count; ++i)
    {
        const litryn_text_rule *r = &v.rules[i];
        if (r->page >= v.page_count || r->line < v.pages[r->page].first_line ||
            r->line - v.pages[r->page].first_line >= v.pages[r->page].line_count ||
            !litryn_font_face_id(r->face.value) || litryn_font_face_id(r->face.value) > faces ||
            r->inline_start >= r->inline_end || r->materialized_size <= 0 || !r->units_per_em ||
            r->gradient > v.gradient_count ||
            (i && (r->page < v.rules[i - 1].page || r->line < v.rules[i - 1].line)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    /* The distinct outlines are at most the pages' glyph lists together (a page's draws where it
     * has none): the table is sized by the glyphs a document uses, not by every glyph it draws
     * (a long word of one letter drew 262,144 glyphs into a 24 MB table for two outlines). */
    size_t used = 0;
    size_t expected = 0;
    bool by_draw = false;
    for (size_t p = 0; p < v.page_count && !by_draw; ++p)
    {
        const litryn_text_display_page_records *r = &v.page_records[p];
        const litryn_u64 *uses;
        size_t count;
        by_draw = r->first_draw != expected || r->draw_count > v.draw_count - expected;
        expected += by_draw ? 0 : r->draw_count;
        used += by_draw                                             ? 0
                : litryn_text_display_page_glyphs(r, &uses, &count) ? count
                                                                    : r->draw_count;
    }
    if (by_draw || expected != v.draw_count || used > v.draw_count)
    {
        used = v.draw_count;
    }
    size_t maximum = used < limits.outlines ? used : limits.outlines;
    size_t slots = 2;
    while (slots / 2 < maximum)
    {
        if (slots > SIZE_MAX / 2)
        {
            return LITRYN_ERROR_LIMIT;
        }
        slots *= 2;
    }
    if (slots > SIZE_MAX / sizeof(entry))
    {
        return LITRYN_ERROR_LIMIT;
    }
    hb_font_t **fonts = NULL;
    entry *entries = NULL;
    hb_draw_funcs_t *draw = NULL;
    if (staged_bytes > limits.storage_bytes ||
        faces * sizeof(*fonts) > limits.storage_bytes - staged_bytes ||
        slots * sizeof(*entries) > limits.storage_bytes - staged_bytes - faces * sizeof(*fonts))
    {
        return LITRYN_ERROR_LIMIT;
    }
    writer w = {.limits = limits,
                .pdf = bleed != NULL && proof_page == SIZE_MAX,
                .proof_page = proof_page,
                .paging = paging,
                .bleed = bleed,
                .order = order,
                .structure = structure,
                .inks = inks,
                .pdfx = pdfx,
                .graphics = graphics,
                .graphic_count = graphic_count,
                .observe = observe,
                .observer = observer,
                .draw_budget = limits.provider_work,
                .temporary_bytes =
                    staged_bytes + faces * sizeof(*fonts) + slots * sizeof(*entries)};
    w.work.peak_bytes = w.temporary_bytes;
    litryn_result s = litryn_vector_init(&w.bytes, a, 1, 1);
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
        s = litryn_allocate(a, slots * sizeof(*entries), _Alignof(entry), (void **)&entries);
    }
    if (entries)
    {
        memset(entries, 0, slots * sizeof(*entries));
    }
    /* Successful nonzero allocation must produce memory. Keep that invariant
     * explicit across this provider/allocator boundary and failure cleanup. */
    if (s == LITRYN_OK && (!entries || (faces && !fonts)))
    {
        s = LITRYN_ERROR_OUT_OF_MEMORY;
    }
    size_t bytes = 0;
    for (size_t i = 0; s == LITRYN_OK && i < faces; ++i)
    {
        litryn_font_resource resource;
        s = litryn_font_resources_get(v.resources, v.resource_namespace, i + 1, &resource);
        if (s == LITRYN_OK && resource.length > limits.font_bytes - bytes)
        {
            s = LITRYN_ERROR_LIMIT;
        }
        if (s == LITRYN_OK)
        {
            bytes += resource.length;
            s = litryn_font_opentype_open(&resource, &fonts[i]);
        }
    }
    if (s == LITRYN_OK)
    {
        draw = hb_draw_funcs_create();
        if (!draw || hb_draw_funcs_is_immutable(draw))
        {
            s = LITRYN_ERROR_OUT_OF_MEMORY;
        }
        else
        {
            hb_draw_funcs_set_move_to_func(draw, move, NULL, NULL);
            hb_draw_funcs_set_line_to_func(draw, line, NULL, NULL);
            hb_draw_funcs_set_quadratic_to_func(draw, quad, NULL, NULL);
            hb_draw_funcs_set_cubic_to_func(draw, cubic, NULL, NULL);
            hb_draw_funcs_set_close_path_func(draw, close_path, NULL, NULL);
            hb_draw_funcs_set_get_budget_remaining_func(draw, budget, NULL, NULL);
            hb_draw_funcs_make_immutable(draw);
            if (observe)
            {
                observe(observer, 1);
            }
            s = w.pdf ? emit_pdf(&w, &v, fonts, draw, entries, slots, bleed)
                      : emit(&w, &v, fonts, draw, entries, slots);
            text_shades_release(&w);
            mask_regions_release(&w);
        }
    }
    if (observe)
    {
        observe(observer, 3);
    }
    hb_draw_funcs_destroy(draw);
    if (fonts)
    {
        for (size_t i = 0; i < faces; ++i)
        {
            hb_font_destroy(fonts[i]);
        }
    }
    litryn_deallocate(a, fonts, faces * sizeof(*fonts), _Alignof(hb_font_t *));
    litryn_deallocate(a, entries, slots * sizeof(*entries), _Alignof(entry));
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&w.bytes);
        return s;
    }
    w.work.bytes = w.bytes.length;
    w.work.provider_work = limits.provider_work - w.draw_budget;
    *work = w.work;
    *out = w.bytes;
    return LITRYN_OK;
}

static litryn_result render(litryn_allocator a, const litryn_text_display *input,
                            litryn_text_svg_limits limits, litryn_vector *out,
                            litryn_text_svg_work *work, litryn_text_svg_observe_fn observe,
                            void *observer)
{
    if (observe)
    {
        observe(observer, 0);
    }
    litryn_text_display_view view;
    TRY(litryn_text_display_get(input, &view));
    return render_view(a, &view, limits, out, work, observe, observer, 0, NULL, 0, NULL, SIZE_MAX,
                       NULL, NULL, NULL, NULL);
}

litryn_result litryn_text_svg_fragment_observe(litryn_allocator a, const litryn_text_display *d,
                                               litryn_text_svg_limits limits, litryn_vector *out,
                                               litryn_text_svg_work *work,
                                               litryn_text_svg_observe_fn observe, void *observer)
{
    return render(a, d, limits, out, work, observe, observer);
}

typedef struct publication_paint
{
    litryn_allocator allocator;
    litryn_text_display_view *parts;
    litryn_glyph_geometry_page *pages;
    litryn_page_box *boxes;
    litryn_text_display_cluster *clusters;
    litryn_text_draw *draws;
    litryn_text_draw_style *styles; /* Every part's, in part order. */
    /* Every part's gradients, in part order; a copied style's index moved past the earlier
     * parts'. Part 0's own when borrowed. */
    litryn_gradient *gradients;
    size_t gradient_count;
    litryn_stop_table stops; /* The gradients' stops, every part's held again; unused borrowed. */
    litryn_text_rule *rules;
    litryn_glyph_geometry_line *lines; /* Global, in paint order; like the bytes, a PDF's only. */
    unsigned char *seen, *display;
    size_t display_length; /* Only a PDF, which offers text, keeps the parts' bytes. */
    size_t *bases;         /* Per part: its first line, display byte and draw style (three each). */
    size_t parts_count, page_count, cluster_count, draw_count, style_count, rule_count, line_count,
        kept_lines, storage;
    /* Per page: its clusters, draws and the styles, in the arrays above (global numbers, so every
     * base is zero), or part 0's own page records when borrowed. */
    litryn_text_display_page_records *records;
    /* One part already in paint order: the view borrows its page records, rules, lines and bytes
     * instead of copying the whole publication into equal arrays. */
    bool borrowed;
    /* Output's records when some are omitted: the rest, masks numbered again. */
    litryn_text_svg_graphic *kept;
    size_t kept_count;
} publication_paint;

static void publication_destroy(publication_paint *p)
{
#define FREE(field, n, T) litryn_deallocate(p->allocator, p->field, p->n * sizeof(T), _Alignof(T))
    if (p->bases)
    {
        litryn_deallocate(p->allocator, p->bases, 3 * p->parts_count * sizeof(size_t),
                          _Alignof(size_t));
    }
    FREE(parts, parts_count, litryn_text_display_view);
    FREE(pages, page_count, litryn_glyph_geometry_page);
    FREE(boxes, page_count, litryn_page_box);
    FREE(records, page_count, litryn_text_display_page_records);
    if (!p->borrowed)
    {
        FREE(clusters, cluster_count, litryn_text_display_cluster);
        FREE(draws, draw_count, litryn_text_draw);
        FREE(styles, style_count, litryn_text_draw_style);
        FREE(gradients, gradient_count, litryn_gradient);
        FREE(rules, rule_count, litryn_text_rule);
        FREE(lines, kept_lines, litryn_glyph_geometry_line);
        FREE(display, display_length, unsigned char);
    }
    FREE(seen, line_count, unsigned char);
    FREE(kept, kept_count, litryn_text_svg_graphic);
    litryn_stop_table_destroy(&p->stops);
#undef FREE
}

static litryn_result reserve_paint(publication_paint *p, size_t count, size_t width,
                                   size_t alignment, size_t storage_cap, void **out)
{
    if (count > (storage_cap - p->storage) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (count)
    {
        TRY(litryn_allocate(p->allocator, count * width, alignment, out));
        memset(*out, 0, count * width);
        p->storage += count * width;
    }
    return LITRYN_OK;
}

static litryn_result paint_count(size_t n, size_t *remaining, size_t *total)
{
    if (n > *remaining || n > SIZE_MAX - *total)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *remaining -= n;
    *total += n;
    return LITRYN_OK;
}

/* Blank pages, when given, stand in for displays: a publication with no story has
 * pages and no text. */
/* Whether one part's arrays are already exactly what the copy below would build: lines in their
 * own order, each line's clusters and glyphs contiguous where the previous line's end, and each
 * record naming its own line, glyph and cluster. Reads only; any difference takes the copy. */
static bool in_paint_order(const litryn_text_display_view *v, const litryn_text_svg_line *order,
                           size_t line_count, bool omit)
{
    if (line_count != v->line_count)
    {
        return false;
    }
    for (size_t i = 0; omit && i < line_count; ++i)
    {
        if (order[i].omitted)
        {
            return false; /* Its lines are copied, an omitted one empty. */
        }
    }
    size_t cluster = 0;
    size_t glyph = 0;
    size_t rule = 0;
    size_t previous_page = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        const litryn_glyph_geometry_line *line = &v->lines[i];
        if (order[i].display != 0 || order[i].line != i || line->first_cluster != cluster ||
            line->first_glyph != glyph || line->page < previous_page ||
            line->cluster_count > v->cluster_count - cluster ||
            line->glyph_count > v->draw_count - glyph)
        {
            return false;
        }
        previous_page = line->page;
        if (line->page >= v->page_count)
        {
            return false;
        }
        const litryn_text_display_page_records *r = &v->page_records[line->page];
        if (cluster < r->first_cluster || glyph < r->first_draw ||
            line->cluster_count > r->cluster_count ||
            cluster - r->first_cluster > r->cluster_count - line->cluster_count ||
            line->glyph_count > r->draw_count ||
            glyph - r->first_draw > r->draw_count - line->glyph_count)
        {
            return false;
        }
        /* In a chunk whose lines ascend, the first and last record of each run decide it. */
        const bool ascending = litryn_text_display_lines_ascending(r);
        for (size_t k = 0; k < line->cluster_count; ++k)
        {
            if (ascending && k && k + 1 < line->cluster_count)
            {
                k = line->cluster_count - 2;
                continue;
            }
            if (litryn_text_display_page_cluster(r, cluster + k - r->first_cluster).geometry.line !=
                i)
            {
                return false;
            }
        }
        for (size_t k = 0; k < line->glyph_count; ++k)
        {
            if (ascending && k && k + 1 < line->glyph_count)
            {
                k = line->glyph_count - 2;
                continue;
            }
            if (litryn_text_display_page_draw(r, glyph + k - r->first_draw).geometry.line != i)
            {
                return false;
            }
        }
        for (; rule < v->rule_count && v->rules[rule].line == i; ++rule)
        {
        }
        cluster += line->cluster_count;
        glyph += line->glyph_count;
    }
    return cluster == v->cluster_count && glyph == v->draw_count && rule == v->rule_count;
}

/* The borrowed view: only pages and boxes are built; everything else is part 0's. */
static litryn_result publication_borrow(publication_paint *p, litryn_text_svg_limits limits,
                                        bool keep_text, litryn_text_display_view *out)
{
    const litryn_text_display_view *v = &p->parts[0];
    TRY(reserve_paint(p, p->page_count, sizeof(*p->pages), _Alignof(litryn_glyph_geometry_page),
                      limits.storage_bytes, (void **)&p->pages));
    TRY(reserve_paint(p, p->page_count, sizeof(*p->boxes), _Alignof(litryn_page_box),
                      limits.storage_bytes, (void **)&p->boxes));
    p->borrowed = true;
    p->rules = (litryn_text_rule *)v->rules;
    /* Like the copy, only a PDF keeps the lines and the bytes. */
    p->lines = keep_text ? (litryn_glyph_geometry_line *)v->lines : NULL;
    p->display = keep_text ? (unsigned char *)v->display : NULL;
    p->cluster_count = v->cluster_count;
    p->draw_count = v->draw_count;
    p->style_count = v->draw_style_count;
    p->rule_count = v->rule_count;
    p->kept_lines = keep_text ? v->line_count : 0;
    p->display_length = keep_text ? v->display_length : 0;
    for (size_t page = 0; page < p->page_count; ++page)
    {
        p->boxes[page] = v->page_boxes[page];
        p->pages[page] =
            (litryn_glyph_geometry_page){.input_page = page,
                                         .block_extent = p->boxes[page].consumed_flow_extent,
                                         .blank = p->boxes[page].blank,
                                         .overfull = p->boxes[page].overfull};
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        if (v->lines[i].page >= p->page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_glyph_geometry_page *page = &p->pages[v->lines[i].page];
        ++page->line_count;
        page->cluster_count += v->lines[i].cluster_count;
        page->glyph_count += v->lines[i].glyph_count;
    }
    size_t lines = 0;
    size_t cluster = 0;
    size_t glyph = 0;
    for (size_t i = 0; i < p->page_count; ++i)
    {
        p->pages[i].first_line = lines;
        p->pages[i].first_cluster = cluster;
        p->pages[i].first_glyph = glyph;
        lines += p->pages[i].line_count;
        cluster += p->pages[i].cluster_count;
        glyph += p->pages[i].glyph_count;
        /* The part's own pages are these: its records are borrowed as they are. */
        if (p->page_count != v->page_count ||
            v->page_records[i].first_cluster != p->pages[i].first_cluster ||
            v->page_records[i].cluster_count != p->pages[i].cluster_count ||
            v->page_records[i].first_draw != p->pages[i].first_glyph ||
            v->page_records[i].draw_count != p->pages[i].glyph_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    *out = (litryn_text_display_view){.publication =
                                          limits.publication ? limits.publication : v->publication,
                                      .resource_namespace = v->resource_namespace,
                                      .resources = v->resources,
                                      .pages = p->pages,
                                      .page_boxes = p->boxes,
                                      .page_count = p->page_count,
                                      .page_records = v->page_records,
                                      .draw_count = p->draw_count,
                                      .draw_style_count = p->style_count,
                                      .gradients = v->gradients,
                                      .gradient_count = v->gradient_count,
                                      .stops = v->stops,
                                      .rules = p->rules,
                                      .rule_count = p->rule_count,
                                      .cluster_count = p->cluster_count,
                                      .display = p->display,
                                      .display_length = p->display_length,
                                      .lines = p->lines,
                                      .line_count = v->line_count,
                                      .framed = true};
    return LITRYN_OK;
}

/* A 32-bit record index of the merged view (litryn_glyph_geometry_cluster), refused rather
 * than truncated when several stories together pass it. */
static litryn_result fit(size_t value, litryn_u32 *out)
{
    if (value >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *out = (litryn_u32)value;
    return LITRYN_OK;
}

static litryn_result publication_collect(publication_paint *p,
                                         const litryn_text_display *const *parts, size_t count,
                                         const litryn_page_box *blank, size_t blank_count,
                                         const litryn_text_svg_line *order, size_t line_count,
                                         size_t records, litryn_text_svg_limits limits,
                                         bool keep_text, litryn_text_display_view *out)
{
    if ((blank ? count || line_count : !parts || !count) || (line_count && !order) || !records ||
        !limits.storage_bytes || !litryn_allocator_is_valid(p->allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_count(count, &records, &p->parts_count));
    TRY(reserve_paint(p, count, sizeof(*p->parts), _Alignof(litryn_text_display_view),
                      limits.storage_bytes, (void **)&p->parts));
    /* Sized to the parts (DEVELOPMENT "No artificial limits"): no part table. */
    if (count > SIZE_MAX / (3 * sizeof(size_t)))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(reserve_paint(p, 3 * count, sizeof(size_t), _Alignof(size_t), limits.storage_bytes,
                      (void **)&p->bases));
    /* Reserved above for every part; with no part there is no table and no loop below. */
    size_t *bases = p->bases;
    if (count && !bases)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t *line_base = bases;
    size_t *display_base = count ? bases + count : NULL;
    size_t *style_base = count ? bases + 2 * count : NULL;
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t k = 0; k < i; ++k)
        {
            if (parts[i] == parts[k])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_text_display_view *v = &p->parts[i];
        TRY(litryn_text_display_get(parts[i], v));
        if (!v->framed || (i && (v->resources != p->parts[0].resources ||
                                 v->resource_namespace != p->parts[0].resource_namespace ||

                                 v->page_count != p->parts[0].page_count)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        line_base[i] = p->line_count;
        TRY(paint_count(v->line_count, &records, &p->line_count));
        TRY(paint_count(v->cluster_count, &records, &p->cluster_count));
        TRY(paint_count(v->draw_count, &records, &p->draw_count));
        style_base[i] = p->style_count;
        TRY(paint_count(v->draw_style_count, &records, &p->style_count));
        TRY(paint_count(v->gradient_count, &records, &p->gradient_count));
        if (p->gradient_count >= UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        if (p->style_count > UINT32_MAX)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(paint_count(v->rule_count, &records, &p->rule_count));
        if (keep_text)
        {
            if (v->display_length > SIZE_MAX - p->display_length)
            {
                return LITRYN_ERROR_LIMIT;
            }
            display_base[i] = p->display_length;
            p->display_length += v->display_length;
        }
    }
    /* A repeated line's records count again (litryn_text_svg_line.repeated). */
    size_t repeated = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        if (!order[i].repeated)
        {
            continue;
        }
        if (order[i].display >= count || repeated == limits.repeat_count ||
            order[i].line >= p->parts[order[i].display].line_count ||
            limits.repeats[repeated].page >= p->parts[order[i].display].page_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_text_display_view *v = &p->parts[order[i].display];
        const litryn_glyph_geometry_line *line = &v->lines[order[i].line];
        size_t lo = 0, hi = v->rule_count, rules = 0;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (v->rules[mid].line < order[i].line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (; lo < v->rule_count && v->rules[lo].line == order[i].line; ++lo)
        {
            ++rules;
        }
        ++repeated;
        TRY(paint_count(1, &records, &p->line_count));
        TRY(paint_count(line->cluster_count, &records, &p->cluster_count));
        TRY(paint_count(line->glyph_count, &records, &p->draw_count));
        TRY(paint_count(rules, &records, &p->rule_count));
    }
    if (p->line_count != line_count || repeated != limits.repeat_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(paint_count(blank ? blank_count : p->parts[0].page_count, &records, &p->page_count));
    if (!blank && count == 1 && in_paint_order(&p->parts[0], order, line_count, keep_text))
    {
        return publication_borrow(p, limits, keep_text, out);
    }
#define ALLOC(field, n, T) \
    TRY(reserve_paint(p, p->n, sizeof(T), _Alignof(T), limits.storage_bytes, (void **)&p->field))
    ALLOC(pages, page_count, litryn_glyph_geometry_page);
    ALLOC(boxes, page_count, litryn_page_box);
    ALLOC(clusters, cluster_count, litryn_text_display_cluster);
    ALLOC(draws, draw_count, litryn_text_draw);
    ALLOC(styles, style_count, litryn_text_draw_style);
    ALLOC(gradients, gradient_count, litryn_gradient);
    ALLOC(rules, rule_count, litryn_text_rule);
    p->kept_lines = keep_text ? line_count : 0;
    ALLOC(lines, kept_lines, litryn_glyph_geometry_line);
    ALLOC(seen, line_count, unsigned char);
    ALLOC(display, display_length, unsigned char);
#undef ALLOC
    for (size_t i = 0, gradient_base = 0; i < count; ++i)
    {
        size_t style_page = 0;
        for (size_t k = 0; k < p->parts[i].draw_style_count; ++k)
        {
            const litryn_text_display_page_records *r =
                litryn_text_display_seek(&p->parts[i], &style_page, k, 2);
            litryn_text_draw_style *st = &p->styles[style_base[i] + k];
            *st = r->styles[k - r->first_style];
            if (st->gradient > p->parts[i].gradient_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            st->gradient += st->gradient ? (litryn_u32)gradient_base : 0;
        }
        if (p->parts[i].gradient_count)
        {
            memcpy(p->gradients + gradient_base, p->parts[i].gradients,
                   p->parts[i].gradient_count * sizeof(*p->gradients));
        }
        /* Each part's stops held again in the publication's own lists. */
        if (!i)
        {
            TRY(litryn_stop_table_init(&p->stops, p->allocator));
        }
        for (size_t k = 0; k < p->parts[i].gradient_count; ++k)
        {
            litryn_gradient *g = &p->gradients[gradient_base + k];
            TRY(litryn_stop_table_translate_gradient(&p->stops, p->parts[i].stops, g->stops,
                                                     &g->stops));
        }
        gradient_base += p->parts[i].gradient_count;
    }
    const size_t held = litryn_stop_table_bytes(&p->stops);
    if (held > limits.storage_bytes - p->storage)
    {
        return LITRYN_ERROR_LIMIT;
    }
    p->storage += held;
    for (size_t i = 0; keep_text && i < count; ++i)
    {
        if (p->parts[i].display_length)
        {
            memcpy(p->display + display_base[i], p->parts[i].display, p->parts[i].display_length);
        }
    }
    for (size_t page = 0; page < p->page_count; ++page)
    {
        p->boxes[page] = blank ? blank[page] : p->parts[0].page_boxes[page];
        for (size_t i = 1; i < count; ++i)
        {
            const litryn_page_box box = p->parts[i].page_boxes[page];
            if (!litryn_page_box_same_layout(p->boxes[page], box))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            p->boxes[page].blank &= box.blank;
            p->boxes[page].overfull |= box.overfull;
            if (box.consumed_flow_extent > p->boxes[page].consumed_flow_extent)
            {
                p->boxes[page].consumed_flow_extent = box.consumed_flow_extent;
            }
        }
        p->pages[page] =
            (litryn_glyph_geometry_page){.input_page = page,
                                         .block_extent = p->boxes[page].consumed_flow_extent,
                                         .blank = p->boxes[page].blank,
                                         .overfull = p->boxes[page].overfull};
    }
    /* What output writes of the lines: a PDF or a standalone page (which keep the text) leaves an
     * omitted line in its place with no cluster, glyph or rule. */
    size_t cluster = 0;
    size_t glyph = 0;
    size_t rule = 0;
    size_t omitted[3] = {0}; /* Clusters, glyphs and rules left out. */
    size_t previous_page = 0;
    repeated = 0;
    for (size_t i = 0; i < line_count; ++i)
    {
        const litryn_text_svg_line ref = order[i];
        if (ref.display >= count || ref.line >= p->parts[ref.display].line_count ||
            (!ref.repeated && p->seen[line_base[ref.display] + ref.line]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* A repeated line takes its own page, and its records move there by its offsets. */
        const litryn_text_svg_repeat *moved = ref.repeated ? &limits.repeats[repeated++] : NULL;
        p->seen[line_base[ref.display] + ref.line] |= !ref.repeated;
        const litryn_text_display_view *v = &p->parts[ref.display];
        const litryn_glyph_geometry_line *line = &v->lines[ref.line];
        const size_t at = moved ? moved->page : line->page;
        const litryn_layout_unit dx = moved ? moved->inline_offset : 0;
        const litryn_layout_unit dy = moved ? moved->block_offset : 0;
        if (at < previous_page)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        previous_page = at;
        if (keep_text)
        {
            p->lines[i] = *line;
            p->lines[i].first_cluster = cluster;
            p->lines[i].first_glyph = glyph;
            p->lines[i].page = at;
            p->lines[i].block_start += dy;
            p->lines[i].baseline += dy;
            p->lines[i].block_end += dy;
            p->lines[i].inline_origin += dx;
        }
        litryn_glyph_geometry_page *page = &p->pages[at];
        ++page->line_count;
        const bool omit = keep_text && ref.omitted;
        const size_t clusters = omit ? 0 : line->cluster_count;
        const size_t glyphs = omit ? 0 : line->glyph_count;
        if (omit)
        {
            p->lines[i].cluster_count = p->lines[i].glyph_count = 0;
            omitted[0] += line->cluster_count;
            omitted[1] += line->glyph_count;
        }
        page->cluster_count += clusters;
        page->glyph_count += glyphs;
        const litryn_text_display_page_records *from = &v->page_records[line->page];
        for (size_t k = 0; k < clusters; ++k)
        {
            litryn_text_display_cluster c = litryn_text_display_page_cluster(
                from, line->first_cluster + k - from->first_cluster);
            TRY(fit(i, &c.geometry.line));
            TRY(fit(glyph + c.geometry.first_glyph - line->first_glyph, &c.geometry.first_glyph));
            c.text_start += display_base[ref.display];
            if (moved)
            {
                TRY(fit(at, &c.geometry.page));
                c.geometry.inline_start += dx;
                c.geometry.inline_end += dx;
            }
            p->clusters[cluster + k] = c;
        }
        for (size_t k = 0; k < glyphs; ++k)
        {
            litryn_text_draw draw =
                litryn_text_display_page_draw(from, line->first_glyph + k - from->first_draw);
            TRY(fit(i, &draw.geometry.line));
            TRY(fit(cluster + draw.geometry.cluster - line->first_cluster, &draw.geometry.cluster));
            draw.style += (litryn_u32)style_base[ref.display];
            if (moved)
            {
                TRY(fit(at, &draw.geometry.page));
                draw.geometry.inline_origin += dx;
                draw.geometry.block_origin += dy;
            }
            p->draws[glyph + k] = draw;
        }
        size_t lo = 0;
        size_t hi = v->rule_count;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            if (v->rules[mid].line < ref.line)
            {
                lo = mid + 1;
            }
            else
            {
                hi = mid;
            }
        }
        for (; lo < v->rule_count && v->rules[lo].line == ref.line; ++lo)
        {
            if (rule + omitted[2] == p->rule_count)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            if (omit)
            {
                ++omitted[2];
                continue;
            }
            p->rules[rule] = v->rules[lo];
            if (p->rules[rule].gradient)
            {
                /* Its gradient's index moved past the earlier parts', as a style's is. */
                if (p->rules[rule].gradient > v->gradient_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
                for (size_t k = 0; k < ref.display; ++k)
                {
                    p->rules[rule].gradient += (litryn_u32)p->parts[k].gradient_count;
                }
            }
            if (moved)
            {
                p->rules[rule].page = at;
                p->rules[rule].inline_start += dx;
                p->rules[rule].inline_end += dx;
                p->rules[rule].baseline += dy;
                if (p->rules[rule].axes[0] || p->rules[rule].axes[1])
                {
                    /* A turned rule's turn moves with its line, as its glyphs' origins do. */
                    p->rules[rule].place[0] += dx;
                    p->rules[rule].place[1] += dy;
                    p->rules[rule].anchor[0] += dx;
                    p->rules[rule].anchor[1] += dy;
                }
            }
            p->rules[rule++].line = i;
        }
        cluster += clusters;
        glyph += glyphs;
    }
    if (cluster + omitted[0] != p->cluster_count || glyph + omitted[1] != p->draw_count ||
        rule + omitted[2] != p->rule_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t lines = 0;
    cluster = 0;
    glyph = 0;
    for (size_t i = 0; i < p->page_count; ++i)
    {
        p->pages[i].first_line = lines;
        p->pages[i].first_cluster = cluster;
        p->pages[i].first_glyph = glyph;
        lines += p->pages[i].line_count;
        cluster += p->pages[i].cluster_count;
        glyph += p->pages[i].glyph_count;
    }
    TRY(reserve_paint(p, p->page_count, sizeof(*p->records),
                      _Alignof(litryn_text_display_page_records), limits.storage_bytes,
                      (void **)&p->records));
    for (size_t i = 0; i < p->page_count; ++i)
    {
        const litryn_glyph_geometry_page *g = &p->pages[i];
        p->records[i] = (litryn_text_display_page_records){
            .clusters = g->cluster_count ? p->clusters + g->first_cluster : NULL,
            .draws = g->glyph_count ? p->draws + g->first_glyph : NULL,
            .styles = p->styles,
            .cluster_count = g->cluster_count,
            .draw_count = g->glyph_count,
            .style_count = p->style_count,
            .page = i,
            .first_cluster = g->first_cluster,
            .first_draw = g->first_glyph};
    }
    /* No story holds no face: the publication names its pages' resources
     * (litryn_text_svg_publication_blank). */
    const litryn_u64 publication =
        blank || limits.publication ? limits.publication : p->parts[0].publication;
    const litryn_u64 resources = blank ? publication : p->parts[0].resource_namespace;
    /* Only fields used by the paint backend are projected. This view never
     * escapes as a text display, and has no semantic or editable-source owner. */
    *out = (litryn_text_display_view){.publication = publication,
                                      .resource_namespace = resources,
                                      .resources = blank ? NULL : p->parts[0].resources,
                                      .pages = p->pages,
                                      .page_boxes = p->boxes,
                                      .page_count = p->page_count,
                                      .page_records = p->records,
                                      .draw_count = glyph,
                                      .draw_style_count = p->style_count,
                                      .gradients = p->gradients,
                                      .gradient_count = p->gradient_count,
                                      .stops = &p->stops,
                                      .rules = p->rules,
                                      .rule_count = rule,
                                      .cluster_count = cluster,
                                      .display = p->display,
                                      .display_length = p->display_length,
                                      .lines = p->lines,
                                      .line_count = line_count,
                                      .framed = true};
    return LITRYN_OK;
}

/* Output leaves omitted records out: a mask's ordinal is its place among its page's kept
 * definitions. Nothing is copied when none is omitted. */
static litryn_result publication_keep(publication_paint *p, const litryn_text_svg_graphic *graphics,
                                      size_t count, litryn_text_svg_limits limits, bool *filtered)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i)
    {
        kept += !graphics[i].omitted;
    }
    *filtered = kept != count;
    if (!*filtered)
    {
        return LITRYN_OK;
    }
    if (kept)
    {
        TRY(reserve_paint(p, kept, sizeof(litryn_text_svg_graphic),
                          _Alignof(litryn_text_svg_graphic), limits.storage_bytes,
                          (void **)&p->kept));
    }
    p->kept_count = kept;
    const size_t most = page_masks(graphics, count);
    size_t *renumbered = NULL;
    if (most)
    {
        TRY(reserve_paint(p, most, sizeof(*renumbered), _Alignof(size_t), limits.storage_bytes,
                          (void **)&renumbered));
    }
    litryn_result r = LITRYN_OK;
    size_t seen = 0, written = 0;
    size_t page = SIZE_MAX;
    size_t at = 0;
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_text_svg_graphic *g = &graphics[i];
        if (g->page != page)
        {
            page = g->page;
            seen = written = 0;
        }
        if (g->op == LITRYN_TEXT_SVG_MASK_OPEN)
        {
            r = written < (unsigned)-1 ? LITRYN_OK : LITRYN_ERROR_LIMIT;
            renumbered[seen++] = g->omitted ? 0 : ++written;
        }
        if (g->omitted)
        {
            continue;
        }
        p->kept[at] = *g;
        if (g->op == LITRYN_TEXT_SVG_OPEN && g->scope.mask)
        {
            /* A kept scope names an omitted mask, or none. */
            r = g->scope.mask <= seen && renumbered[g->scope.mask - 1]
                    ? r
                    : LITRYN_ERROR_INVALID_ARGUMENT;
            p->kept[at].scope.mask = r == LITRYN_OK ? (unsigned)renumbered[g->scope.mask - 1] : 0;
        }
        ++at;
    }
    if (renumbered)
    {
        litryn_deallocate(p->allocator, renumbered, most * sizeof(*renumbered), _Alignof(size_t));
        p->storage -= most * sizeof(*renumbered);
    }
    return r;
}

static litryn_result publication_output(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_page_box *blank, size_t blank_count, const litryn_text_svg_line *order,
    size_t line_count, const litryn_text_svg_graphic *graphics, size_t graphic_count,
    size_t records, litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work,
    const litryn_text_svg_page_extent *bleed, size_t proof_page, litryn_text_svg_paging *paging,
    const litryn_text_svg_structure *structure, const litryn_text_svg_inks *inks)
{
    if (!out || !work || graphic_count > records)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    records -= graphic_count;
    publication_paint p = {.allocator = a};
    litryn_text_display_view v;
    litryn_result status = publication_collect(&p, parts, count, blank, blank_count, order,
                                               line_count, records, limits, bleed != NULL, &v);
    if (status == LITRYN_OK && bleed)
    {
        bool filtered = false;
        status = publication_keep(&p, graphics, graphic_count, limits, &filtered);
        if (filtered)
        {
            graphics = p.kept;
            graphic_count = p.kept_count;
        }
    }
    litryn_text_svg_observe_fn observe = paging ? paging->observe : NULL;
    if (status == LITRYN_OK && observe)
    {
        observe(paging->observer, 0);
    }
    if (status == LITRYN_OK)
    {
        status = render_view(a, &v, limits, out, work, observe, observe ? paging->observer : NULL,
                             p.storage, graphics, graphic_count, bleed, proof_page, paging, order,
                             structure, inks);
    }
    publication_destroy(&p);
    return status;
}

litryn_result litryn_text_svg_publication_fragment(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, size_t records, litryn_text_svg_limits limits, litryn_vector *out,
    litryn_text_svg_work *work)
{
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, NULL, SIZE_MAX, NULL, NULL, NULL);
}

litryn_result
litryn_text_svg_publication_blank(litryn_allocator a, const litryn_page_box *pages,
                                  size_t page_count, const litryn_text_svg_graphic *graphics,
                                  size_t graphic_count, const litryn_text_svg_page_extent *bleed,
                                  size_t proof_page, const litryn_text_svg_inks *inks,
                                  size_t records, litryn_text_svg_limits limits, litryn_vector *out,
                                  litryn_text_svg_work *work, litryn_text_svg_paging *paging)
{
    static const litryn_page_box none;
    return publication_output(a, NULL, 0, pages ? pages : &none, page_count, NULL, 0, graphics,
                              graphic_count, records, limits, out, work, bleed, proof_page, paging,
                              NULL, inks);
}

litryn_result litryn_text_svg_publication_pages(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, size_t records, litryn_text_svg_limits limits, litryn_vector *out,
    litryn_text_svg_work *work, litryn_text_svg_paging *paging)
{
    if (!paging || !paging->spans || !paging->keys || !paging->key_ends)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, NULL, SIZE_MAX, paging, NULL, NULL);
}

litryn_result litryn_text_svg_publication_pdf(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, const litryn_text_svg_page_extent *bleed,
    const litryn_text_svg_structure *structure, const litryn_text_svg_inks *inks, size_t records,
    litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work)
{
    if (!bleed)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, bleed, SIZE_MAX, NULL, structure, inks);
}

litryn_result litryn_text_svg_publication_page(
    litryn_allocator a, const litryn_text_display *const *parts, size_t count,
    const litryn_text_svg_line *order, size_t line_count, const litryn_text_svg_graphic *graphics,
    size_t graphic_count, const litryn_text_svg_page_extent *bleed, size_t page, size_t records,
    litryn_text_svg_limits limits, litryn_vector *out, litryn_text_svg_work *work)
{
    if (!bleed || page == SIZE_MAX)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return publication_output(a, parts, count, NULL, 0, order, line_count, graphics, graphic_count,
                              records, limits, out, work, bleed, page, NULL, NULL, NULL);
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

litryn_result litryn_text_svg_rule_outline(litryn_text_svg_outlines *o, const litryn_text_rule *r,
                                           litryn_vector *out)
{
    if (!o || !r || !out || !o->view || !o->view->rules || r < o->view->rules ||
        r >= o->view->rules + o->view->rule_count || !litryn_font_face_id(r->face.value) ||
        litryn_font_face_id(r->face.value) > o->faces)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector points, kept;
    TRY(litryn_vector_init(&points, o->allocator, sizeof(int64_t), _Alignof(int64_t)));
    litryn_layout_unit box[4];
    bool square = true, cut = false;
    const size_t index = (size_t)(r - o->view->rules);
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

litryn_result litryn_text_svg_rule_segments(litryn_text_svg_outlines *o, const litryn_text_rule *r,
                                            size_t *count)
{
    if (!o || !r || !count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!r->bent && !rule_skips(r))
    {
        *count = 5;
        return LITRYN_OK;
    }
    litryn_vector segments;
    TRY(litryn_vector_init(&segments, o->allocator, sizeof(litryn_path_segment),
                           _Alignof(litryn_path_segment)));
    const litryn_result s = litryn_text_svg_rule_outline(o, r, &segments);
    *count = segments.length;
    litryn_vector_destroy(&segments);
    return s;
}
