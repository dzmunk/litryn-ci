/* PDF fonts (OUTPUT "PDF fonts"): text is shown in the fonts it was set in, embedded as subsets.
 *
 * Each face value a shown glyph is drawn in (its resource and, for a variable face, its instance)
 * is one font: HarfBuzz's subsetter keeps the glyphs shown (a variable face pinned to the instance,
 * so each instance is its own static font), and a TrueType (glyf) program is a CIDFontType2, a CFF
 * one a CIDFontType0 of its CFF table. Its Type 0 dictionary shows two-byte codes through
 * Identity-H: a code is a glyph of the subset.
 *
 * A reader finds words by the boxes the widths give the glyphs, so a glyph that reads as text is as
 * wide as its cluster is set, kerning and tracking included, and a glyph shown as more than one
 * text or width (a space that is also an object's U+FFFC, a glyph a cluster of several glyphs
 * reads through its first, a kerned letter) takes the same code in another variant of the font: a
 * Type 0 dictionary and descendant of its own, with its own widths and ToUnicode, sharing the
 * descriptor and program. A glyph's n-th reading is in variant n. A space keeps the font's width:
 * a reader takes no word from it, and its justification is the next glyph's move.
 *
 * Every glyph stands where layout put it. A line's text matrix sets its first glyph's origin and
 * axes; each glyph after it is moved from where the width leaves the one before by a TJ
 * adjustment, its distance from the baseline by the text rise; its horizontal scale is Tz. */
#include "resource_digest.h"
#include "text_svg_internal.h"
#include <hb-ot.h>
#include <hb-subset.h>
#include <hb.h>
#include <math.h>
#include <string.h>

#define NO_TEXT UINT32_MAX

/* Blocks a text object shows its glyphs in: filled (and stroked) in its colours, or a gradient's
 * clip filled by its shade once the object ends. */
enum
{
    BLOCK_FILL,
    BLOCK_GRADIENT,
    BLOCK_INVISIBLE /* An empty glyph of gradient text outside its gradient's block. */
};

/* Overprinting states a block is shown in: none, both inks (/ov), the fill's alone (/ovf), the
 * stroke's alone (/ovs). */
enum
{
    OVERPRINT_NONE,
    OVERPRINT_BOTH,
    OVERPRINT_FILL,
    OVERPRINT_STROKE
};

/* A variant of a font, a resource of its own: its object, the next of the font's, and the readings
 * it shows, chained. */
typedef struct pdf_resource
{
    size_t object, next, first_reading, readings;
} pdf_resource;

typedef struct pdf_font
{
    litryn_u64 face; /* litryn_font_face_outlines. */
    hb_font_t *instance;
    size_t first_resource, last_resource;
    litryn_u32 variants, codes; /* codes: one past the largest given, 0 the missing glyph's. */
    bool whole; /* Its licence forbids subsetting: each glyph's code is its own number. */
    hb_face_t *subset;
    hb_blob_t *program; /* What FontFile2 or FontFile3 holds. */
    size_t object;      /* Its descriptor's, its program's after it. */
    bool cff;
    char name[64]; /* Its subset tag, '+', and the face's PostScript name. */
} pdf_font;

typedef struct pdf_glyph
{
    litryn_u64 face;
    litryn_u32 glyph, font, readings, code;
    bool empty;     /* It has no outline (a space). */
    double advance; /* Thousandths of an em, as /W writes it. */
    double box[4];  /* Its outline's extent in font units, y up: left, bottom, right, top. */
} pdf_glyph;

/* One text one glyph reads as (NO_TEXT for none), and its width in millionths of an em (NO_WIDTH:
 * the font's). */
typedef struct pdf_reading
{
    litryn_u32 glyph, text, variant;
    int64_t width;
    size_t resource, next; /* The resource that shows it, and that one's next. */
} pdf_reading;

#define NO_WIDTH INT64_MIN

struct pdf_fonts
{
    /* pdf_font, pdf_glyph, pdf_reading and pdf_resource: what the pages so far show. */
    litryn_vector fonts, glyphs, readings, resources;
    pdf_table font_table, glyph_table, reading_table;
    litryn_u32 *draw_reading; /* Per draw of the pages written: its reading, NO_TEXT unshown. */
    size_t draw_count;
};

static litryn_u64 mix(litryn_u64 x)
{
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    x *= UINT64_C(0xc4ceb9fe1a85ec53);
    return x ^ (x >> 33);
}

static pdf_font *font_at(const struct pdf_fonts *p, size_t i)
{
    return &((pdf_font *)p->fonts.data)[i];
}

static pdf_glyph *glyph_at(const struct pdf_fonts *p, size_t i)
{
    return &((pdf_glyph *)p->glyphs.data)[i];
}

static pdf_reading *reading_at(const struct pdf_fonts *p, size_t i)
{
    return &((pdf_reading *)p->readings.data)[i];
}

static pdf_resource *resource_at(const struct pdf_fonts *p, size_t i)
{
    return &((pdf_resource *)p->resources.data)[i];
}

void litryn_text_svg_pdf_fonts_read_release(writer *w)
{
    struct pdf_fonts *p = w->file->fonts;
    if (p)
    {
        litryn_text_svg_pdf_array_release(w, p->draw_reading, p->draw_count, sizeof(litryn_u32),
                                          _Alignof(litryn_u32));
        p->draw_reading = NULL;
        p->draw_count = 0;
    }
}

void litryn_text_svg_pdf_fonts_release(writer *w, hb_font_t **fonts)
{
    struct pdf_fonts *p = w->file->fonts;
    if (!p)
    {
        return;
    }
    litryn_text_svg_pdf_fonts_read_release(w);
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        pdf_font *font = font_at(p, f);
        if (font->instance)
        {
            litryn_font_opentype_release(fonts[litryn_font_face_id(font->face) - 1],
                                         font->instance);
        }
        hb_blob_destroy(font->program);
        hb_face_destroy(font->subset);
    }
    litryn_text_svg_pdf_list_release(w, &p->fonts);
    litryn_text_svg_pdf_list_release(w, &p->glyphs);
    litryn_text_svg_pdf_list_release(w, &p->readings);
    litryn_text_svg_pdf_list_release(w, &p->resources);
    litryn_text_svg_pdf_table_release(w, &p->font_table);
    litryn_text_svg_pdf_table_release(w, &p->glyph_table);
    litryn_text_svg_pdf_table_release(w, &p->reading_table);
    litryn_text_svg_pdf_array_release(w, p, 1, sizeof(*p), _Alignof(struct pdf_fonts));
    w->file->fonts = NULL;
}

static bool same_font(const writer *w, size_t index, const void *key)
{
    return font_at(w->file->fonts, index)->face == *(const litryn_u64 *)key;
}

static bool same_glyph(const writer *w, size_t index, const void *key)
{
    const pdf_glyph *g = key;
    const pdf_glyph *kept = glyph_at(w->file->fonts, index);
    return kept->face == g->face && kept->glyph == g->glyph;
}

static bool same_reading(const writer *w, size_t index, const void *key)
{
    const pdf_reading *r = key;
    const pdf_reading *kept = reading_at(w->file->fonts, index);
    return kept->glyph == r->glyph && kept->text == r->text && kept->width == r->width;
}

/* A big-endian unsigned 16-bit value of table `tag` at `offset`, or `fallback` past its end. */
static unsigned table_u16(hb_face_t *face, hb_tag_t tag, unsigned offset, unsigned fallback)
{
    hb_blob_t *blob = hb_face_reference_table(face, tag);
    unsigned length = 0;
    const unsigned char *data = (const unsigned char *)hb_blob_get_data(blob, &length);
    const unsigned value =
        data && length >= offset + 2 ? (unsigned)data[offset] << 8 | data[offset + 1] : fallback;
    hb_blob_destroy(blob);
    return value;
}

static double table_s16(hb_face_t *face, hb_tag_t tag, unsigned offset)
{
    const unsigned value = table_u16(face, tag, offset, 0);
    return value >= 32768u ? (double)value - 65536.0 : (double)value;
}

/* What PDF writes for n (litryn_text_svg_pdf_number), read back as a reader reads it. */
static double written(double n)
{
    const double magnitude = n < 0 ? -n : n;
    const double value = (double)(litryn_u64)(magnitude * 1000000000.0 + 0.5) / 1000000000.0;
    return n < 0 ? -value : value;
}

/* What PDF writes for a text's size, the least number it writes at the least: at none a reader
 * would take no text. */
static double size_written(const litryn_text_draw_style *st)
{
    return fmax(written((double)st->materialized_size / 4294967296.0), 1e-9);
}

/* The font's program: its subset, each glyph at the code it was shown by, the instance it is pinned
 * to for a variable face; every glyph and table where its licence forbids subsetting. */
static litryn_result font_subset(writer *w, struct pdf_fonts *p, size_t index, hb_font_t **fonts)
{
    pdf_font *font = font_at(p, index);
    hb_face_t *face = hb_font_get_face(fonts[litryn_font_face_id(font->face) - 1]);
    hb_subset_input_t *input = hb_subset_input_create_or_fail();
    if (!input)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result r = LITRYN_OK;
    if (font->whole)
    {
        hb_subset_input_keep_everything(input);
    }
    else
    {
        hb_set_t *kept = hb_subset_input_glyph_set(input);
        hb_map_t *codes = hb_subset_input_old_to_new_glyph_mapping(input);
        hb_map_set(codes, 0, 0);
        bool boxed = false; /* The missing-glyph box, glyph 0, is shown. */
        for (size_t g = 0; g < p->glyphs.length; ++g)
        {
            if (glyph_at(p, g)->font == index)
            {
                boxed = boxed || !glyph_at(p, g)->glyph;
                hb_set_add(kept, glyph_at(p, g)->glyph);
                hb_map_set(codes, glyph_at(p, g)->glyph, glyph_at(p, g)->code);
            }
        }
        /* What a PDF reader does not read: layout, hinting, colour and bitmap tables. */
        static const hb_tag_t dropped[] = {
            HB_TAG('G', 'S', 'U', 'B'), HB_TAG('G', 'P', 'O', 'S'), HB_TAG('G', 'D', 'E', 'F'),
            HB_TAG('B', 'A', 'S', 'E'), HB_TAG('J', 'S', 'T', 'F'), HB_TAG('M', 'A', 'T', 'H'),
            HB_TAG('k', 'e', 'r', 'n'), HB_TAG('C', 'O', 'L', 'R'), HB_TAG('C', 'P', 'A', 'L'),
            HB_TAG('S', 'V', 'G', ' '), HB_TAG('s', 'b', 'i', 'x'), HB_TAG('C', 'B', 'D', 'T'),
            HB_TAG('C', 'B', 'L', 'C'), HB_TAG('E', 'B', 'D', 'T'), HB_TAG('E', 'B', 'L', 'C'),
            HB_TAG('E', 'B', 'S', 'C'), HB_TAG('g', 'a', 's', 'p'), HB_TAG('h', 'd', 'm', 'x'),
            HB_TAG('L', 'T', 'S', 'H'), HB_TAG('V', 'D', 'M', 'X'), HB_TAG('v', 'h', 'e', 'a'),
            HB_TAG('v', 'm', 't', 'x'), HB_TAG('V', 'O', 'R', 'G'), HB_TAG('S', 'T', 'A', 'T'),
            HB_TAG('D', 'S', 'I', 'G'), HB_TAG('m', 'e', 't', 'a'), HB_TAG('c', 'm', 'a', 'p')};
        hb_set_t *drop = hb_subset_input_set(input, HB_SUBSET_SETS_DROP_TABLE_TAG);
        for (size_t k = 0; k < sizeof(dropped) / sizeof(dropped[0]); ++k)
        {
            hb_set_add(drop, dropped[k]);
        }
        hb_subset_input_set_flags(
            input, HB_SUBSET_FLAGS_NO_HINTING | HB_SUBSET_FLAGS_NO_LAYOUT_CLOSURE |
                       HB_SUBSET_FLAGS_NO_BIDI_CLOSURE | HB_SUBSET_FLAGS_DOWNGRADE_CFF2 |
                       HB_SUBSET_FLAGS_CFF_IDENTITY_CHARSET |
                       (boxed ? HB_SUBSET_FLAGS_NOTDEF_OUTLINE : 0u));
    }
    if (hb_ot_var_has_data(face))
    {
        /* Each axis at the instance the glyphs were drawn in (font_resources.h). */
        unsigned axes = 0;
        const float *coordinates = hb_font_get_var_coords_design(font->instance, &axes);
        hb_ot_var_axis_info_t info[16];
        unsigned count = sizeof(info) / sizeof(info[0]);
        for (unsigned start = 0; r == LITRYN_OK && start < axes; start += count)
        {
            count = sizeof(info) / sizeof(info[0]);
            (void)hb_ot_var_get_axis_infos(face, start, &count, info);
            for (unsigned k = 0; k < count && start + k < axes; ++k)
            {
                if (!hb_subset_input_pin_axis_location(input, face, info[k].tag,
                                                       coordinates[start + k]))
                {
                    r = LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            if (!count)
            {
                r = LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    hb_subset_plan_t *plan = r == LITRYN_OK ? hb_subset_plan_create_or_fail(face, input) : NULL;
    hb_subset_input_destroy(input);
    if (!plan)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    const hb_map_t *codes = hb_subset_plan_old_to_new_glyph_mapping(plan);
    for (size_t g = 0; r == LITRYN_OK && g < p->glyphs.length; ++g)
    {
        const pdf_glyph *glyph = glyph_at(p, g);
        if (glyph->font == index && hb_map_get(codes, glyph->glyph) != glyph->code)
        {
            r = LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    font->subset = r == LITRYN_OK ? hb_subset_plan_execute_or_fail(plan) : NULL;
    hb_subset_plan_destroy(plan);
    if (r != LITRYN_OK || !font->subset)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    const unsigned held = hb_face_get_glyph_count(font->subset);
    hb_blob_t *cff = hb_face_reference_table(font->subset, HB_TAG('C', 'F', 'F', ' '));
    font->cff = hb_blob_get_length(cff) > 0;
    if (font->cff)
    {
        font->program = cff;
    }
    else
    {
        hb_blob_destroy(cff);
        hb_blob_t *glyf = hb_face_reference_table(font->subset, HB_TAG('g', 'l', 'y', 'f'));
        const bool outlines = hb_blob_get_length(glyf) > 0 || held == 1;
        hb_blob_destroy(glyf);
        if (!outlines)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A CFF2 program PDF has no font type for. */
        }
        font->program = hb_face_reference_blob(font->subset);
    }
    const unsigned length = hb_blob_get_length(font->program);
    if (!length || held > 0x10000u || held == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > w->limits.output_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The subset tag: six capitals from its program's digest, so equal subsets name alike. */
    unsigned char digest[32];
    unsigned program_length = 0;
    const unsigned char *program =
        (const unsigned char *)hb_blob_get_data(font->program, &program_length);
    TRY(litryn_resource_digest(program, program_length, digest));
    for (size_t k = 0; k < 6; ++k)
    {
        font->name[k] = (char)('A' + digest[k] % 26);
    }
    font->name[6] = '+';
    char postscript[56];
    unsigned postscript_length = sizeof(postscript);
    (void)hb_ot_name_get_utf8(face, HB_OT_NAME_ID_POSTSCRIPT_NAME, HB_LANGUAGE_INVALID,
                              &postscript_length, postscript);
    size_t named = 7;
    for (unsigned k = 0; k < postscript_length && named + 1 < sizeof(font->name); ++k)
    {
        const char c = postscript[k];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.')
        {
            font->name[named++] = c;
        }
    }
    if (named == 7)
    {
        memcpy(font->name + named, "Font", 4);
        named += 4;
    }
    font->name[named] = '\0';
    return LITRYN_OK;
}

/* Whether a text is one space of any width, which a reader takes no word from. */
static bool text_space(const writer *w, litryn_u32 text)
{
    size_t length = 0;
    const unsigned char *bytes = litryn_text_svg_pdf_text(w, text, &length);
    litryn_u32 c = 0;
    if (!length || litryn_text_svg_utf8_scalar(bytes, length, &c) != length)
    {
        return false;
    }
    return c == 0x20 || c == 0x09 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x202f || c == 0x205f || c == 0x3000;
}

/* The width a glyph that reads as `text` is shown with: its cluster's extent as the text matrix
 * sets it, in millionths of an em, a box within a thousandth of a point of the cluster's. */
static litryn_result reading_width(const writer *w, const litryn_glyph_geometry_cluster *c,
                                   litryn_u32 text, const litryn_text_draw *d,
                                   const litryn_text_draw_style *st, int64_t *width)
{
    *width = NO_WIDTH;
    if (text == NO_TEXT || text_space(w, text))
    {
        return LITRYN_OK;
    }
    /* From the glyph to the cluster's right, its whole extent from a turned glyph. */
    const litryn_layout_unit right =
        c->inline_end > c->inline_start ? c->inline_end : c->inline_start;
    const litryn_layout_unit left =
        c->inline_end > c->inline_start ? c->inline_start : c->inline_end;
    const litryn_layout_unit from = litryn_text_draw_style_turned(st) ||
                                            d->geometry.inline_origin > right ||
                                            d->geometry.inline_origin < left
                                        ? left
                                        : d->geometry.inline_origin;
    const litryn_layout_unit extent = right - from;
    const double size = size_written(st);
    const double scale = written((double)d->geometry.horizontal_scale_numerator /
                                 (double)d->geometry.horizontal_scale_denominator * 100.0);
    if (!d->geometry.horizontal_scale_numerator || !d->geometry.horizontal_scale_denominator ||
        !(scale > 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Spaced a thousand million ems apart, it keeps the face's own. */
    const double millionths = (double)extent / 4294967296.0 / (size * scale / 100.0) * 1e6;
    *width = millionths < 1e15 ? (int64_t)(millionths + 0.5) : NO_WIDTH;
    return LITRYN_OK;
}

/* The glyph a cluster's text is shown on: of an upright cluster, the one nearest its left; of a
 * turned one, its first. */
static size_t cluster_reader(litryn_text_display_records_reader *records,
                             const litryn_text_display_cluster *c)
{
    const size_t first = c->geometry.first_glyph;
    if (c->geometry.glyph_count < 2)
    {
        return first;
    }
    const litryn_layout_unit left = c->geometry.inline_start < c->geometry.inline_end
                                        ? c->geometry.inline_start
                                        : c->geometry.inline_end;
    size_t best = first;
    litryn_u64 distance = UINT64_MAX;
    for (size_t g = first; g - first < c->geometry.glyph_count; ++g)
    {
        const litryn_text_draw d = litryn_text_display_read_draw(records, g);
        if (litryn_text_draw_style_turned(litryn_text_display_read_style(records, &d)))
        {
            return first;
        }
        const litryn_u64 apart = d.geometry.inline_origin < left
                                     ? (litryn_u64)left - (litryn_u64)d.geometry.inline_origin
                                     : (litryn_u64)d.geometry.inline_origin - (litryn_u64)left;
        if (apart < distance)
        {
            distance = apart;
            best = g;
        }
    }
    return best;
}

/* The font face value `face` is, its instance opened where it is first shown. */
static litryn_result font_find(writer *w, struct pdf_fonts *p, litryn_u64 face, hb_font_t **fonts,
                               size_t *out)
{
    TRY(litryn_text_svg_pdf_find(w, &p->font_table, mix(face), same_font, &face, out));
    if (*out < p->fonts.length)
    {
        return LITRYN_OK;
    }
    hb_font_t *base = fonts[litryn_font_face_id(face) - 1];
    pdf_font font = {
        .face = face, .first_resource = SIZE_MAX, .last_resource = SIZE_MAX, .codes = 1};
    font.whole = table_u16(hb_font_get_face(base), HB_TAG('O', 'S', '/', '2'), 8, 0) & 0x0100u;
    TRY(litryn_text_svg_pdf_room(w, &p->fonts, 1));
    TRY(litryn_font_opentype_instance(base, face, &font.instance));
    return litryn_text_svg_pdf_push(w, &p->fonts, &font);
}

/* A glyph of font `font`: its code, and its width and extent in the font's instance, the latter for
 * what may paint over what (litryn_text_svg_pdf_draw_box). */
static litryn_result glyph_find(writer *w, struct pdf_fonts *p, size_t font, litryn_u32 glyph,
                                size_t *out)
{
    pdf_font *f = font_at(p, font);
    pdf_glyph g = {.face = f->face, .glyph = glyph, .font = (litryn_u32)font};
    TRY(litryn_text_svg_pdf_find(w, &p->glyph_table, mix(f->face ^ mix(glyph)), same_glyph, &g,
                                 out));
    if (*out < p->glyphs.length)
    {
        return LITRYN_OK;
    }
    if (w->work.outlines == w->limits.outlines)
    {
        return LITRYN_ERROR_LIMIT;
    }
    g.code = f->whole || !glyph ? glyph : f->codes;
    if (g.code > 0xffffu)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    f->codes = g.code < f->codes ? f->codes : g.code + 1;
    TRY(litryn_font_opentype_empty(f->instance, glyph, &g.empty));
    const double upem = (double)hb_face_get_upem(hb_font_get_face(f->instance));
    g.advance = written((double)hb_font_get_glyph_h_advance(f->instance, glyph) * 1000.0 / upem);
    hb_glyph_extents_t e = {0, 0, 0, 0};
    if (!g.empty && hb_font_get_glyph_extents(f->instance, glyph, &e))
    {
        const double x0 = e.x_bearing;
        const double x1 = (double)e.x_bearing + e.width;
        const double y0 = e.y_bearing;
        const double y1 = (double)e.y_bearing + e.height;
        g.box[0] = x0 < x1 ? x0 : x1;
        g.box[1] = y0 < y1 ? y0 : y1;
        g.box[2] = x0 < x1 ? x1 : x0;
        g.box[3] = y0 < y1 ? y1 : y0;
    }
    ++w->work.outlines;
    return litryn_text_svg_pdf_push(w, &p->glyphs, &g);
}

/* What a glyph reads as, and the variant of its font that says so. */
static litryn_result reading_find(writer *w, struct pdf_fonts *p, pdf_reading r, size_t *out)
{
    TRY(litryn_text_svg_pdf_find(
        w, &p->reading_table, mix(((litryn_u64)r.glyph << 32 ^ r.text) + mix((litryn_u64)r.width)),
        same_reading, &r, out));
    if (*out < p->readings.length)
    {
        return LITRYN_OK;
    }
    pdf_glyph *g = glyph_at(p, r.glyph);
    pdf_font *f = font_at(p, g->font);
    r.variant = g->readings++;
    if (r.variant == f->variants)
    {
        const pdf_resource resource = {.next = SIZE_MAX, .first_reading = SIZE_MAX};
        r.resource = p->resources.length;
        *(f->last_resource == SIZE_MAX ? &f->first_resource
                                       : &resource_at(p, f->last_resource)->next) = r.resource;
        f->last_resource = r.resource;
        ++f->variants;
        TRY(litryn_text_svg_pdf_push(w, &p->resources, &resource));
    }
    else
    {
        r.resource = f->first_resource;
        for (litryn_u32 k = 0; k < r.variant; ++k)
        {
            r.resource = resource_at(p, r.resource)->next;
        }
    }
    pdf_resource *shown = resource_at(p, r.resource);
    r.next = shown->first_reading;
    shown->first_reading = *out;
    ++shown->readings;
    return litryn_text_svg_pdf_push(w, &p->readings, &r);
}

static litryn_result draws_read(writer *w, struct pdf_fonts *p, const litryn_text_display_view *v,
                                hb_font_t **fonts)
{
    /* The run records partition the draws by cluster, in order. Decide which glyph shows the
     * text and give it its width while that same cluster is in hand. */
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, 0);
    size_t i = 0;
    for (size_t c = 0; c < v->cluster_count; ++c)
    {
        ++w->work.pdf_font_clusters;
        const litryn_text_display_cluster cluster = litryn_text_display_read_cluster(&records, c);
        if (cluster.geometry.first_glyph != i || cluster.geometry.glyph_count > v->draw_count - i)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t reads = cluster_reader(&records, &cluster);
        for (const size_t end = i + cluster.geometry.glyph_count; i < end; ++i)
        {
            const litryn_text_draw d = litryn_text_display_read_draw(&records, i);
            if (d.geometry.cluster != c)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_text_draw_style *st = litryn_text_display_read_style(&records, &d);
            const litryn_u32 text = i == reads ? w->text_codes[c] : NO_TEXT;
            p->draw_reading[i] = NO_TEXT;
            if (st->materialized_size <= 0 || d.geometry.line >= v->line_count ||
                litryn_text_svg_pdf_scope_hidden(w, w->line_scope[d.geometry.line]))
            {
                continue;
            }
            const litryn_u64 face = litryn_font_face_outlines(d.geometry.face.value);
            if (!litryn_font_face_id(face) || !fonts[litryn_font_face_id(face) - 1])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            size_t font = 0;
            size_t glyph = 0;
            size_t reading = 0;
            TRY(font_find(w, p, face, fonts, &font));
            TRY(glyph_find(w, p, font, d.geometry.glyph, &glyph));
            pdf_reading r = {.glyph = (litryn_u32)glyph, .text = text, .width = NO_WIDTH};
            TRY(reading_width(w, &cluster.geometry, text, &d, st, &r.width));
            TRY(reading_find(w, p, r, &reading));
            p->draw_reading[i] = (litryn_u32)reading;
        }
    }
    return i == v->draw_count ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_text_svg_pdf_fonts_read(writer *w, const litryn_text_display_view *v,
                                             hb_font_t **fonts)
{
    struct pdf_fonts *p = w->file->fonts;
    if (!p)
    {
        const litryn_allocator a = w->bytes.allocator;
        TRY(litryn_text_svg_pdf_array(w, 1, sizeof(*p), _Alignof(struct pdf_fonts), (void **)&p));
        memset(p, 0, sizeof(*p));
        w->file->fonts = p;
        TRY(litryn_vector_init(&p->fonts, a, sizeof(pdf_font), _Alignof(pdf_font)));
        TRY(litryn_vector_init(&p->glyphs, a, sizeof(pdf_glyph), _Alignof(pdf_glyph)));
        TRY(litryn_vector_init(&p->readings, a, sizeof(pdf_reading), _Alignof(pdf_reading)));
        TRY(litryn_vector_init(&p->resources, a, sizeof(pdf_resource), _Alignof(pdf_resource)));
    }
    if (v->draw_count >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_text_svg_pdf_array(w, v->draw_count, sizeof(litryn_u32), _Alignof(litryn_u32),
                                  (void **)&p->draw_reading));
    p->draw_count = v->draw_count;
    return draws_read(w, p, v, fonts);
}

bool litryn_text_svg_pdf_draw_shown(const writer *w, size_t draw)
{
    const struct pdf_fonts *p = w->file->fonts;
    return p && draw < p->draw_count && p->draw_reading[draw] != NO_TEXT;
}

bool litryn_text_svg_pdf_draw_reads(const writer *w, size_t draw)
{
    const struct pdf_fonts *p = w->file->fonts;
    return litryn_text_svg_pdf_draw_shown(w, draw) &&
           reading_at(p, p->draw_reading[draw])->text != NO_TEXT;
}

litryn_result litryn_text_svg_pdf_draw_box(const writer *w, litryn_text_display_records_reader *r,
                                           size_t draw, double box[4])
{
    const struct pdf_fonts *p = w->file->fonts;
    box[0] = box[1] = HUGE_VAL;
    box[2] = box[3] = -HUGE_VAL;
    if (!litryn_text_svg_pdf_draw_shown(w, draw))
    {
        return LITRYN_OK;
    }
    const pdf_glyph *g = glyph_at(p, reading_at(p, p->draw_reading[draw])->glyph);
    if (g->empty)
    {
        return LITRYN_OK;
    }
    const litryn_text_draw d = litryn_text_display_read_draw(r, draw);
    const litryn_text_draw_style *st = litryn_text_display_read_style(r, &d);
    double m[6];
    TRY(litryn_text_svg_transform(&d, st, m));
    /* A stroke reaches past the outline by its miter, at most twice its width at limit 4. */
    const double room = 2.0 * (double)st->pen.width / 4294967296.0;
    for (size_t k = 0; k < 4; ++k)
    {
        const double x = g->box[k & 1 ? 2 : 0];
        const double y = g->box[k & 2 ? 3 : 1];
        const double px = m[0] * x + m[2] * y + m[4];
        const double py = m[1] * x + m[3] * y + m[5];
        box[0] = px - room < box[0] ? px - room : box[0];
        box[1] = py - room < box[1] ? py - room : box[1];
        box[2] = px + room > box[2] ? px + room : box[2];
        box[3] = py + room > box[3] ? py + room : box[3];
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_font_resources(writer *w)
{
    const struct pdf_fonts *p = w->file->fonts;
    if (!p->resources.length)
    {
        return LITRYN_OK;
    }
    TRY(literal(w, "/Font << "));
    for (size_t r = 0; r < p->resources.length; ++r)
    {
        TRY(literal(w, "/F"));
        TRY(integer(w, r));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_pdf_reference(w, resource_at(p, r)->object));
    }
    return literal(w, ">> ");
}

static litryn_result hex(writer *w, litryn_u32 value, unsigned digits)
{
    static const char hexits[] = "0123456789ABCDEF";
    char text[8];
    for (unsigned i = 0; i < digits; ++i)
    {
        text[i] = hexits[(value >> ((digits - 1 - i) * 4)) & 15u];
    }
    return litryn_text_svg_append(w, text, digits);
}

/* A reading's width, in thousandths of an em as /W writes it. */
static double reading_advance(const struct pdf_fonts *p, const pdf_reading *reading)
{
    return reading->width == NO_WIDTH ? glyph_at(p, reading->glyph)->advance
                                      : (double)reading->width / 1000.0;
}

/* Resource `r` of font `font`: its Type 0 dictionary, its CIDFont with the widths its codes are
 * shown with, and its ToUnicode, each code to what it reads as, UTF-16BE (the empty string for a
 * cluster's glyph after its first). by_code: scratch, a reading per code. */
static litryn_result resource_objects(writer *w, const pdf_font *font, const pdf_resource *r,
                                      litryn_u32 *by_code)
{
    const struct pdf_fonts *p = w->file->fonts;
    for (litryn_u32 code = 0; code < font->codes; ++code)
    {
        by_code[code] = UINT32_MAX;
    }
    for (size_t k = r->first_reading; k != SIZE_MAX; k = reading_at(p, k)->next)
    {
        by_code[glyph_at(p, reading_at(p, k)->glyph)->code] = (litryn_u32)k;
    }
    const size_t count = r->readings;
    const size_t id = r->object;
    TRY(litryn_text_svg_pdf_object(w, id));
    TRY(literal(w, "<< /Type /Font /Subtype /Type0 /BaseFont /"));
    TRY(literal(w, font->name));
    TRY(literal(w, " /Encoding /Identity-H /DescendantFonts ["));
    TRY(litryn_text_svg_pdf_reference(w, id + 1));
    TRY(literal(w, "] /ToUnicode "));
    TRY(litryn_text_svg_pdf_reference(w, id + 2));
    TRY(literal(w, ">>\nendobj\n"));
    TRY(litryn_text_svg_pdf_object(w, id + 1));
    TRY(literal(w, font->cff ? "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /"
                             : "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /"));
    TRY(literal(w, font->name));
    TRY(literal(w, " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> "
                   "/FontDescriptor "));
    TRY(litryn_text_svg_pdf_reference(w, font->object));
    /* Its widths, a run of consecutive codes to an array. */
    TRY(literal(w, "/W ["));
    bool run = false;
    for (litryn_u32 code = 0; code < font->codes; ++code)
    {
        if (by_code[code] == UINT32_MAX)
        {
            TRY(literal(w, run ? "]" : ""));
            run = false;
            continue;
        }
        if (!run)
        {
            TRY(integer(w, code));
            TRY(literal(w, " ["));
        }
        else
        {
            TRY(literal(w, " "));
        }
        run = true;
        TRY(number(w, reading_advance(p, reading_at(p, by_code[code]))));
    }
    TRY(literal(w, run ? "]" : ""));
    TRY(literal(w, font->cff ? "] >>\nendobj\n" : "] /CIDToGIDMap /Identity >>\nendobj\n"));
    TRY(litryn_text_svg_pdf_object(w, id + 2));
    TRY(literal(w, "<< "));
    TRY(litryn_text_svg_pdf_body_begin(w));
    TRY(literal(w, "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
                   "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
                   "/CMapName /Adobe-Identity-UCS def /CMapType 2 def\n"
                   "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n"));
    size_t done = 0;
    for (litryn_u32 code = 0; code < font->codes; ++code)
    {
        if (by_code[code] == UINT32_MAX)
        {
            continue;
        }
        if (done % 100 == 0)
        {
            TRY(literal(w, done ? "endbfchar\n" : ""));
            TRY(integer(w, count - done < 100 ? count - done : 100));
            TRY(literal(w, " beginbfchar\n"));
        }
        ++done;
        TRY(literal(w, "<"));
        TRY(hex(w, code, 4));
        TRY(literal(w, "> <"));
        const litryn_u32 text = reading_at(p, by_code[code])->text;
        size_t length = 0;
        const unsigned char *bytes =
            text == NO_TEXT ? NULL : litryn_text_svg_pdf_text(w, text, &length);
        for (size_t at = 0; at < length;)
        {
            litryn_u32 value = 0;
            at += litryn_text_svg_utf8_scalar(bytes + at, length - at, &value);
            if (value >= 0x10000)
            {
                value -= 0x10000;
                TRY(hex(w, 0xd800u + (value >> 10), 4));
                TRY(hex(w, 0xdc00u + (value & 0x3ffu), 4));
            }
            else
            {
                TRY(hex(w, value, 4));
            }
        }
        TRY(literal(w, ">\n"));
    }
    TRY(literal(w, done ? "endbfchar\n" : ""));
    TRY(literal(w, "endcmap CMapName currentdict /CMap defineresource pop end end\n"));
    return litryn_text_svg_pdf_body_end(w);
}

/* Font f's descriptor and program. */
static litryn_result font_objects(writer *w, const pdf_font *font)
{
    const size_t id = font->object;
    /* Its descriptor, from the subset's own tables (head, post, OS/2, hhea). */
    hb_font_t *metrics = hb_font_create(font->subset);
    const double upem = (double)hb_face_get_upem(font->subset);
    hb_font_set_scale(metrics, (int)upem, (int)upem);
    hb_position_t ascent = 0;
    hb_position_t descent = 0;
    hb_position_t cap = 0;
    (void)hb_ot_metrics_get_position_with_fallback(metrics, HB_OT_METRICS_TAG_HORIZONTAL_ASCENDER,
                                                   &ascent);
    (void)hb_ot_metrics_get_position_with_fallback(metrics, HB_OT_METRICS_TAG_HORIZONTAL_DESCENDER,
                                                   &descent);
    (void)hb_ot_metrics_get_position_with_fallback(metrics, HB_OT_METRICS_TAG_CAP_HEIGHT, &cap);
    hb_font_destroy(metrics);
    const hb_tag_t head = HB_TAG('h', 'e', 'a', 'd');
    const hb_tag_t post = HB_TAG('p', 'o', 's', 't');
    const double box[4] = {table_s16(font->subset, head, 36) * 1000 / upem,
                           table_s16(font->subset, head, 38) * 1000 / upem,
                           table_s16(font->subset, head, 40) * 1000 / upem,
                           table_s16(font->subset, head, 42) * 1000 / upem};
    const double italic =
        table_s16(font->subset, post, 4) + (double)table_u16(font->subset, post, 6, 0) / 65536.0;
    const bool fixed = table_u16(font->subset, post, 14, 0) != 0;
    TRY(litryn_text_svg_pdf_object(w, id));
    TRY(literal(w, "<< /Type /FontDescriptor /FontName /"));
    TRY(literal(w, font->name));
    TRY(literal(w, " /Flags "));
    TRY(integer(w, 4u | (fixed ? 1u : 0u) | (italic != 0 ? 64u : 0u)));
    TRY(literal(w, " /FontBBox ["));
    TRY(litryn_text_svg_pdf_numbers(w, box, 4));
    TRY(literal(w, "] /ItalicAngle "));
    TRY(number(w, italic));
    TRY(literal(w, " /Ascent "));
    TRY(number(w, (double)ascent * 1000 / upem));
    TRY(literal(w, " /Descent "));
    TRY(number(w, (double)descent * 1000 / upem));
    TRY(literal(w, " /CapHeight "));
    TRY(number(w, (double)cap * 1000 / upem));
    TRY(literal(w, font->cff ? " /StemV 80 /FontFile3 " : " /StemV 80 /FontFile2 "));
    TRY(litryn_text_svg_pdf_reference(w, id + 1));
    TRY(literal(w, ">>\nendobj\n"));
    unsigned length = 0;
    const unsigned char *program = (const unsigned char *)hb_blob_get_data(font->program, &length);
    TRY(litryn_text_svg_pdf_object(w, id + 1));
    if (font->cff)
    {
        TRY(literal(w, "<< /Subtype /CIDFontType0C "));
    }
    else
    {
        TRY(literal(w, "<< /Length1 "));
        TRY(integer(w, length));
        TRY(literal(w, " "));
    }
    return litryn_text_svg_pdf_generated(w, program, length);
}

litryn_result litryn_text_svg_pdf_font_objects(writer *w, hb_font_t **fonts)
{
    struct pdf_fonts *p = w->file->fonts;
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        pdf_font *font = font_at(p, f);
        TRY(font_subset(w, p, f, fonts));
        TRY(litryn_text_svg_pdf_take(w, 2, &font->object));
        TRY(font_objects(w, font));
        litryn_u32 *by_code = NULL;
        TRY(litryn_text_svg_pdf_array(w, font->codes, sizeof(litryn_u32), _Alignof(litryn_u32),
                                      (void **)&by_code));
        litryn_result r = LITRYN_OK;
        for (size_t k = font->first_resource; r == LITRYN_OK && k != SIZE_MAX;
             k = resource_at(p, k)->next)
        {
            r = litryn_text_svg_pdf_take(w, 3, &resource_at(p, k)->object);
            r = r == LITRYN_OK ? resource_objects(w, font, resource_at(p, k), by_code) : r;
        }
        litryn_text_svg_pdf_array_release(w, by_code, font->codes, sizeof(litryn_u32),
                                          _Alignof(litryn_u32));
        TRY(r);
    }
    return LITRYN_OK;
}

/* A TJ array holds adjustments and strings of glyph codes. Write the delimiters once
 * when changing between them or entering or leaving the array. */
static litryn_result set_tj(writer *w, pdf_show *s, pdf_tj_state next)
{
    if (s->tj != next)
    {
        if (next == PDF_TJ_CLOSED)
        {
            TRY(literal(w, s->tj == PDF_TJ_STRING ? ">]TJ\n" : "]TJ\n"));
        }
        else if (next == PDF_TJ_ARRAY)
        {
            TRY(literal(w, s->tj == PDF_TJ_CLOSED ? "[" : ">"));
        }
        else
        {
            TRY(literal(w, s->tj == PDF_TJ_CLOSED ? "[<" : "<"));
        }
        s->tj = next;
    }
    return LITRYN_OK;
}

void litryn_text_svg_pdf_show_span(pdf_show *s, const unsigned char *text, size_t length)
{
    s->span_text = text;
    s->span_length = length;
    s->span_wanted = true;
}

/* Close the text object: its span first, which the next one continues reading as nothing. */
static litryn_result show_close(writer *w, pdf_show *s)
{
    if (s->block == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(set_tj(w, s, PDF_TJ_CLOSED));
    if (s->span_open)
    {
        TRY(literal(w, "EMC\n"));
        s->span_open = false;
        s->span_length = 0;
    }
    TRY(literal(w, "ET\n"));
    if (s->block == BLOCK_GRADIENT)
    {
        /* The glyphs' outlines clip (render mode 7); the shade fills what they clip. */
        TRY(literal(w, "/tg"));
        TRY(integer(w, s->shade));
        TRY(literal(w, " sh\n"));
    }
    s->block = SIZE_MAX;
    return literal(w, "Q\n");
}

litryn_result litryn_text_svg_pdf_show_end(writer *w, pdf_show *s)
{
    TRY(show_close(w, s));
    s->span_wanted = false;
    return LITRYN_OK;
}

static litryn_result show_number(writer *w, int64_t thousandths)
{
    const litryn_u64 magnitude =
        thousandths < 0 ? (litryn_u64)(-(thousandths + 1)) + 1 : (litryn_u64)thousandths;
    char text[32];
    size_t length = 0;
    if (thousandths < 0)
    {
        text[length++] = '-';
    }
    const litryn_u64 whole = magnitude / 1000;
    const litryn_u64 fraction = magnitude % 1000;
    if (whole)
    {
        char digits[20];
        const char *begin = decimal(digits + sizeof(digits), whole);
        memcpy(text + length, begin, (size_t)(digits + sizeof(digits) - begin));
        length += (size_t)(digits + sizeof(digits) - begin);
    }
    if (fraction)
    {
        text[length++] = '.';
        unsigned digits = 3;
        litryn_u64 rest = fraction;
        while (rest % 10 == 0)
        {
            rest /= 10;
            --digits;
        }
        for (unsigned k = digits; k-- > 0;)
        {
            text[length + k] = (char)('0' + rest % 10);
            rest /= 10;
        }
        length += digits;
    }
    return litryn_text_svg_append(w, text, length);
}

/* The overprinting state a filled (and stroked) glyph needs (LANGUAGE §5). */
static unsigned overprint_of(const litryn_text_draw_style *st, bool stroked)
{
    const bool fill = litryn_text_svg_text_overprints(st->color, &st->ink);
    if (!stroked)
    {
        return fill ? OVERPRINT_BOTH : OVERPRINT_NONE;
    }
    const bool stroke = litryn_text_svg_text_overprints(st->pen.color, &st->pen.ink);
    return fill && stroke ? OVERPRINT_BOTH
           : fill         ? OVERPRINT_FILL
           : stroke       ? OVERPRINT_STROKE
                          : OVERPRINT_NONE;
}

litryn_result litryn_text_svg_pdf_show(writer *w, pdf_show *s,
                                       litryn_text_display_records_reader *r, size_t i,
                                       hb_font_t **fonts, hb_draw_funcs_t *draw_funcs)
{
    const struct pdf_fonts *p = w->file->fonts;
    if (!litryn_text_svg_pdf_draw_shown(w, i))
    {
        return LITRYN_OK;
    }
    const litryn_text_draw d = litryn_text_display_read_draw(r, i);
    const litryn_text_draw_style *st = litryn_text_display_read_style(r, &d);
    const pdf_reading *reading = reading_at(p, p->draw_reading[i]);
    const pdf_glyph *glyph = glyph_at(p, reading->glyph);
    const size_t resource = reading->resource;
    const bool stroked = st->pen.width != 0;
    size_t block = BLOCK_FILL;
    size_t shade = 0;
    unsigned overprint = overprint_of(st, stroked && !st->gradient);
    const bool inked = !glyph->empty;
    if (st->gradient)
    {
        TRY(litryn_text_svg_text_shade_find(w, r->view, st->gradient, d.geometry.line, &shade));
        block = inked || (s->block == BLOCK_GRADIENT && s->shade == shade) ? BLOCK_GRADIENT
                                                                           : BLOCK_INVISIBLE;
        overprint = block == BLOCK_INVISIBLE                               ? OVERPRINT_NONE
                    : litryn_text_svg_text_overprints(st->color, &st->ink) ? OVERPRINT_BOTH
                                                                           : OVERPRINT_NONE;
    }
    /* A glyph that paints nothing shows in whatever text object is open. */
    const bool joins = !inked && s->block != SIZE_MAX;
    if (!joins && (s->block != block || s->shade != shade || s->overprint != overprint))
    {
        static const char *const states[] = {"", "/ov gs\n", "/ovf gs\n", "/ovs gs\n"};
        w->file->overprints = w->file->overprints || overprint == OVERPRINT_BOTH;
        w->file->overprint_fill = w->file->overprint_fill || overprint == OVERPRINT_FILL;
        w->file->overprint_stroke = w->file->overprint_stroke || overprint == OVERPRINT_STROKE;
        TRY(show_close(w, s));
        TRY(literal(w, "q\n"));
        TRY(literal(w, states[overprint]));
        TRY(literal(w, block == BLOCK_GRADIENT    ? "BT\n7 Tr\n"
                       : block == BLOCK_INVISIBLE ? "BT\n3 Tr\n"
                                                  : "BT\n"));
        /* Inside q, what the page set: its black, upright text at 100% with no rise. */
        *s = (pdf_show){.block = block,
                        .shade = shade,
                        .overprint = overprint,
                        .resource = SIZE_MAX,
                        .cluster = UINT32_MAX,
                        .scale = 100,
                        .mode = block == BLOCK_GRADIENT    ? 7
                                : block == BLOCK_INVISIBLE ? 3
                                                           : 0,
                        .span_text = s->span_text,
                        .span_length = s->span_length,
                        .span_wanted = s->span_wanted};
    }
    if (!joins && block == BLOCK_FILL &&
        (st->color != s->color || memcmp(&st->ink, &s->ink, sizeof(st->ink)) != 0))
    {
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(st->color ? litryn_text_svg_pdf_color(w, st->color, &st->ink, false)
                      : litryn_text_svg_pdf_color(w, 0, &litryn_text_svg_black_ink, false));
        s->color = st->color;
        s->ink = st->ink;
    }
    const unsigned char mode = joins ? s->mode : block == BLOCK_FILL ? (stroked ? 2 : 0) : s->mode;
    if (!joins && block == BLOCK_FILL && stroked && !litryn_text_pen_equal(&st->pen, &s->pen))
    {
        /* Its pen in user space, as a text-stroke's is whatever the glyph's scale or turn. */
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(litryn_text_svg_pdf_pen(w, &st->pen));
        s->pen = st->pen;
    }
    if (mode != s->mode)
    {
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(integer(w, mode));
        TRY(literal(w, " Tr\n"));
        s->mode = mode;
    }
    const double size = size_written(st);
    if (resource != s->resource || size != s->size)
    {
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(literal(w, "/F"));
        TRY(integer(w, resource));
        TRY(literal(w, " "));
        TRY(number(w, size));
        TRY(literal(w, " Tf\n"));
        s->resource = resource;
        s->size = size;
    }
    const litryn_glyph_geometry_glyph *g = &d.geometry;
    if (!g->horizontal_scale_numerator || !g->horizontal_scale_denominator ||
        (inked && !st->units_per_em))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its expansion (OUTPUT "PDF fonts"): the horizontal scale, the glyph's alone. */
    const double scale = written((double)g->horizontal_scale_numerator /
                                 (double)g->horizontal_scale_denominator * 100.0);
    if (scale != s->scale)
    {
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(number(w, scale));
        TRY(literal(w, " Tz\n"));
        s->scale = scale;
    }
    int64_t axes[4] = {0, 0, 0, 0};
    litryn_result mapped = LITRYN_OK;
    const bool matrix = litryn_text_draw_style_matrix(st, axes, &mapped);
    TRY(mapped);
    const bool turned = litryn_text_draw_style_turned(st);
    const litryn_u32 cluster = g->cluster;
    /* The text matrix's axes: the glyph's inline axis, and its block axis y up. */
    const double linear[4] = {matrix ? (double)axes[0] / 4294967296.0 : 1,
                              matrix ? (double)axes[1] / 4294967296.0 : 0,
                              matrix ? (double)(-axes[2]) / 4294967296.0 : 0,
                              matrix ? -((double)axes[3] / 4294967296.0) : -1};
    const double x = (double)g->inline_origin / 4294967296.0;
    const double y = (double)g->block_origin / 4294967296.0;
    const double unit = s->size * s->scale / 100.0 / 1000.0; /* A thousandth, in user space. */
    if (!s->placed || matrix != s->turned || memcmp(axes, s->axes, sizeof(axes)) != 0 ||
        (turned && cluster != s->cluster))
    {
        /* A line's first glyph, a change of axes, or a turned cluster: its own text matrix. */
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        const double m[6] = {linear[0], linear[1], linear[2], linear[3], x, y};
        TRY(litryn_text_svg_pdf_numbers(w, m, 6));
        TRY(literal(w, "Tm\n"));
        for (size_t k = 0; k < 6; ++k)
        {
            s->m[k] = written(m[k]);
        }
        s->origin[0] = x;
        s->origin[1] = y;
        memcpy(s->axes, axes, sizeof(axes));
        s->turned = matrix;
        s->placed = true;
        s->x = 0;
        if (s->rise != 0)
        {
            TRY(literal(w, "0 Ts\n"));
            s->rise = 0;
        }
    }
    else
    {
        /* Where it stands in the line's text space: along the baseline from the matrix's origin
         * as written, off it from the origin exactly. */
        const double det = linear[0] * linear[3] - linear[1] * linear[2];
        const double dx = x - s->m[4];
        const double dy = y - s->m[5];
        const double ex = x - s->origin[0];
        const double ey = y - s->origin[1];
        const double along = (linear[3] * dx - linear[2] * dy) / det;
        const double rise = written((linear[0] * ey - linear[1] * ex) / det);
        if (rise != s->rise)
        {
            TRY(set_tj(w, s, PDF_TJ_CLOSED));
            TRY(number(w, rise));
            TRY(literal(w, " Ts\n"));
            s->rise = rise;
        }
        /* The TJ adjustment from where the widths leave the pen, in thousandths of a thousandth
         * of the font size. A millionth of an em is left to the next move, so the glyph stands
         * within two of its place and widths' rounding writes no adjustment of its own. */
        const double move = (s->x - along) / unit * 1000.0;
        if (!(move > -1e15 && move < 1e15))
        {
            return LITRYN_ERROR_LIMIT;
        }
        const int64_t adjust = (int64_t)(move < 0 ? move - 0.5 : move + 0.5);
        if (adjust > 1 || adjust < -1)
        {
            TRY(set_tj(w, s, PDF_TJ_ARRAY));
            TRY(show_number(w, adjust));
            s->x -= (double)adjust / 1000.0 * unit;
        }
    }
    if (s->span_wanted && !s->span_open)
    {
        TRY(set_tj(w, s, PDF_TJ_CLOSED));
        TRY(literal(w, "/Span << /ActualText "));
        TRY(litryn_text_svg_pdf_text_string(w, s->span_text, s->span_length));
        TRY(literal(w, " >> BDC\n"));
        s->span_open = true;
    }
    TRY(set_tj(w, s, PDF_TJ_STRING));
    TRY(hex(w, glyph->code, 4));
    s->x += reading_advance(p, reading) * unit;
    s->cluster = cluster;
    if (block == BLOCK_GRADIENT && stroked)
    {
        /* Gradient text's stroke: its outline stroked over the shade, as a path (OUTPUT "PDF
         * fonts"), once the shade has filled. */
        bool outlined = false;
        TRY(glyph_stroked(fonts, &d, st, &outlined));
        if (outlined)
        {
            double transform[6];
            TRY(litryn_text_svg_transform(&d, st, transform));
            TRY(show_close(w, s));
            TRY(literal(w, litryn_text_svg_text_overprints(st->pen.color, &st->pen.ink)
                               ? "q /ov gs "
                               : "q "));
            TRY(litryn_text_svg_pdf_pen(w, &st->pen));
            TRY(litryn_text_svg_glyph_stroke_path(w, fonts, draw_funcs, &d, transform));
            TRY(literal(w, " S Q\n"));
        }
    }
    return LITRYN_OK;
}
