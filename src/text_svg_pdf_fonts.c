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
/* A face value without its role in its text (font_resources.h): what names its outlines. */
#define FACE_OUTLINES ((UINT64_C(1) << 56) - 1)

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

typedef struct pdf_font
{
    litryn_u64 face; /* FACE_OUTLINES of the face value. */
    size_t first_resource;
    litryn_u32 variants, codes; /* Codes: its program's glyph count. */
    hb_face_t *subset;
    hb_blob_t *program; /* What FontFile2 or FontFile3 holds. */
    double *widths;     /* Per code, thousandths of an em, as /W writes them. */
    bool cff;
    char name[64]; /* Its subset tag, '+', and the face's PostScript name. */
} pdf_font;

typedef struct pdf_glyph
{
    litryn_u64 face;
    litryn_u32 glyph, font, readings, code;
    bool empty;    /* It has no outline (a space). */
    double box[4]; /* Its outline's extent in font units, y up: left, bottom, right, top. */
} pdf_glyph;

/* One text one glyph reads as (NO_TEXT for none), and its width in millionths of an em (NO_WIDTH:
 * the font's). */
typedef struct pdf_reading
{
    litryn_u32 glyph, text, variant;
    int64_t width;
} pdf_reading;

#define NO_WIDTH INT64_MIN

struct pdf_fonts
{
    litryn_vector fonts, glyphs, readings; /* pdf_font, pdf_glyph, pdf_reading. */
    litryn_u32 *draw_cluster;              /* Per draw: its cluster, UINT32_MAX for none. */
    litryn_u32 *draw_reading;              /* Per draw: its reading, NO_TEXT when not shown. */
    size_t draw_count, resource_count, program_bytes;
};

static litryn_u64 mix(litryn_u64 x)
{
    x ^= x >> 33;
    x *= UINT64_C(0xff51afd7ed558ccd);
    x ^= x >> 33;
    x *= UINT64_C(0xc4ceb9fe1a85ec53);
    return x ^ (x >> 33);
}

static litryn_result charge(writer *w, size_t bytes)
{
    if (bytes > w->limits.storage_bytes - w->temporary_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->temporary_bytes += bytes;
    if (w->temporary_bytes > w->work.peak_bytes)
    {
        w->work.peak_bytes = w->temporary_bytes;
    }
    return LITRYN_OK;
}

static litryn_result plan_array(writer *w, size_t count, size_t width, size_t alignment, void **out)
{
    if (count > (w->limits.storage_bytes - w->temporary_bytes) / width)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(litryn_allocate(w->bytes.allocator, count * width, alignment, out));
    return charge(w, count * width);
}

static void release_array(writer *w, void *array, size_t count, size_t width, size_t alignment)
{
    if (array)
    {
        litryn_deallocate(w->bytes.allocator, array, count * width, alignment);
        w->temporary_bytes -= count * width;
    }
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

void litryn_text_svg_pdf_fonts_release(writer *w)
{
    struct pdf_fonts *p = w->font_plan;
    if (!p)
    {
        return;
    }
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        pdf_font *font = font_at(p, f);
        release_array(w, font->widths, font->codes, sizeof(double), _Alignof(double));
        hb_blob_destroy(font->program);
        hb_face_destroy(font->subset);
    }
    w->temporary_bytes -= p->program_bytes;
    w->temporary_bytes -= p->fonts.capacity * sizeof(pdf_font) +
                          p->glyphs.capacity * sizeof(pdf_glyph) +
                          p->readings.capacity * sizeof(pdf_reading);
    litryn_vector_destroy(&p->fonts);
    litryn_vector_destroy(&p->glyphs);
    litryn_vector_destroy(&p->readings);
    release_array(w, p->draw_cluster, p->draw_count, sizeof(litryn_u32), _Alignof(litryn_u32));
    release_array(w, p->draw_reading, p->draw_count, sizeof(litryn_u32), _Alignof(litryn_u32));
    litryn_deallocate(w->bytes.allocator, p, sizeof(*p), _Alignof(struct pdf_fonts));
    w->temporary_bytes -= sizeof(*p);
    w->font_plan = NULL;
}

/* Append one element to a vector charged to the storage budget as it grows. */
static litryn_result push(writer *w, litryn_vector *vector, const void *element)
{
    const size_t before = vector->capacity;
    if (vector->length == vector->capacity)
    {
        const size_t want = vector->capacity ? vector->capacity * 2 : 16;
        if (want > SIZE_MAX / vector->element_size ||
            (want - before) * vector->element_size > w->limits.storage_bytes - w->temporary_bytes)
        {
            return LITRYN_ERROR_LIMIT;
        }
        TRY(litryn_vector_reserve_exact(vector, want));
        TRY(charge(w, (vector->capacity - before) * vector->element_size));
    }
    return litryn_vector_append(vector, element, 1);
}

/* An index in an open-addressing table of `mask` + 1 slots, each the index plus one of what it
 * holds, zero when free: the slot holding `key`'s match, or the free one where it would go. */
typedef bool (*same_fn)(const struct pdf_fonts *, size_t index, const void *key);

static size_t probe(const size_t *table, size_t mask, litryn_u64 hash, const struct pdf_fonts *p,
                    same_fn same, const void *key)
{
    size_t at = (size_t)hash & mask;
    while (table[at] && !same(p, table[at] - 1, key))
    {
        at = (at + 1) & mask;
    }
    return at;
}

static bool same_font(const struct pdf_fonts *p, size_t index, const void *key)
{
    return font_at(p, index)->face == *(const litryn_u64 *)key;
}

static bool same_glyph(const struct pdf_fonts *p, size_t index, const void *key)
{
    const pdf_glyph *g = key;
    return glyph_at(p, index)->face == g->face && glyph_at(p, index)->glyph == g->glyph;
}

static bool same_reading(const struct pdf_fonts *p, size_t index, const void *key)
{
    const pdf_reading *r = key;
    return reading_at(p, index)->glyph == r->glyph && reading_at(p, index)->text == r->text &&
           reading_at(p, index)->width == r->width;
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

/* The font's program: its subset, the instance it is pinned to for a variable face, unless its
 * licence forbids subsetting (OS/2 fsType bit 8), when every glyph and table is kept. */
static litryn_result font_subset(writer *w, struct pdf_fonts *p, size_t index, hb_font_t **fonts)
{
    pdf_font *font = font_at(p, index);
    hb_font_t *base = fonts[litryn_font_face_id(font->face) - 1];
    hb_face_t *face = hb_font_get_face(base);
    const bool whole = table_u16(face, HB_TAG('O', 'S', '/', '2'), 8, 0) & 0x0100u;
    hb_subset_input_t *input = hb_subset_input_create_or_fail();
    if (!input)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    litryn_result r = LITRYN_OK;
    if (whole)
    {
        hb_subset_input_keep_everything(input);
    }
    else
    {
        hb_set_t *kept = hb_subset_input_glyph_set(input);
        for (size_t g = 0; g < p->glyphs.length; ++g)
        {
            if (glyph_at(p, g)->font == index)
            {
                hb_set_add(kept, glyph_at(p, g)->glyph);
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
                       HB_SUBSET_FLAGS_CFF_IDENTITY_CHARSET);
    }
    if (hb_ot_var_has_data(face))
    {
        /* Each axis at the instance the glyphs were drawn in (font_resources.h). */
        hb_font_t *instance = NULL;
        r = litryn_font_opentype_instance(base, font->face, &instance);
        unsigned axes = 0;
        const float *coordinates =
            r == LITRYN_OK ? hb_font_get_var_coords_design(instance, &axes) : NULL;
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
        if (instance)
        {
            litryn_font_opentype_release(base, instance);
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
        pdf_glyph *glyph = glyph_at(p, g);
        if (glyph->font == index)
        {
            const hb_codepoint_t code = hb_map_get(codes, glyph->glyph);
            r = code == HB_MAP_VALUE_INVALID || code > 0xffffu ? LITRYN_ERROR_INVALID_ARGUMENT
                                                               : LITRYN_OK;
            glyph->code = (litryn_u32)code;
        }
    }
    font->subset = r == LITRYN_OK ? hb_subset_plan_execute_or_fail(plan) : NULL;
    hb_subset_plan_destroy(plan);
    if (r != LITRYN_OK || !font->subset)
    {
        return r == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : r;
    }
    font->codes = hb_face_get_glyph_count(font->subset);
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
        const bool outlines = hb_blob_get_length(glyf) > 0 || font->codes == 1;
        hb_blob_destroy(glyf);
        if (!outlines)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* A CFF2 program PDF has no font type for. */
        }
        font->program = hb_face_reference_blob(font->subset);
    }
    const unsigned length = hb_blob_get_length(font->program);
    if (!length || font->codes > 0x10000u || font->codes == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > w->limits.output_bytes)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(charge(w, length));
    p->program_bytes += length;
    /* Its widths, as the subset's hmtx says, in thousandths of an em. */
    TRY(plan_array(w, font->codes, sizeof(double), _Alignof(double), (void **)&font->widths));
    hb_font_t *metrics = hb_font_create(font->subset);
    const unsigned upem = hb_face_get_upem(font->subset);
    hb_font_set_scale(metrics, (int)upem, (int)upem);
    for (litryn_u32 code = 0; code < font->codes; ++code)
    {
        const double width =
            (double)hb_font_get_glyph_h_advance(metrics, code) * 1000.0 / (double)upem;
        font->widths[code] = written(width);
    }
    hb_font_destroy(metrics);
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

/* Find `key` in `table` (mask + 1 slots), adding it with `add` when absent; *out its index. */
static litryn_result find(writer *w, struct pdf_fonts *p, size_t *table, size_t mask,
                          litryn_u64 hash, same_fn same, const void *key, litryn_vector *into,
                          const void *add, size_t *out)
{
    const size_t at = probe(table, mask, hash, p, same, key);
    if (!table[at])
    {
        TRY(push(w, into, add));
        table[at] = into->length;
    }
    *out = table[at] - 1;
    return LITRYN_OK;
}

/* Whether a text is one space of any width, which a reader takes no word from. */
static bool text_space(const writer *w, litryn_u32 text)
{
    const pdf_text_entry *e = &w->text_entries[text];
    litryn_u32 c = 0;
    if (!e->length || litryn_text_svg_utf8_scalar(e->text, e->length, &c) != e->length)
    {
        return false;
    }
    return c == 0x20 || c == 0x09 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x202f || c == 0x205f || c == 0x3000;
}

/* The width a glyph that reads as `text` is shown with: its cluster's extent as the text matrix
 * sets it, in millionths of an em, a box within a thousandth of a point of the cluster's. */
static litryn_result reading_width(const writer *w, const litryn_text_display_view *v, size_t page,
                                   litryn_u32 cluster, litryn_u32 text, const litryn_text_draw *d,
                                   const litryn_text_draw_style *st, int64_t *width)
{
    *width = NO_WIDTH;
    if (text == NO_TEXT || cluster == UINT32_MAX || text_space(w, text))
    {
        return LITRYN_OK;
    }
    /* From the glyph to the cluster's right, its whole extent from a turned glyph. */
    const litryn_text_display_cluster c = cluster_on(v, page, cluster);
    const litryn_layout_unit right = c.geometry.inline_end > c.geometry.inline_start
                                         ? c.geometry.inline_end
                                         : c.geometry.inline_start;
    const litryn_layout_unit left = c.geometry.inline_end > c.geometry.inline_start
                                        ? c.geometry.inline_start
                                        : c.geometry.inline_end;
    const litryn_layout_unit from = litryn_text_draw_style_turned(st) ||
                                            d->geometry.inline_origin > right ||
                                            d->geometry.inline_origin < left
                                        ? left
                                        : d->geometry.inline_origin;
    const litryn_layout_unit extent = right - from;
    const double size = written((double)st->materialized_size / 4294967296.0);
    const double scale = written((double)d->geometry.horizontal_scale_numerator /
                                 (double)d->geometry.horizontal_scale_denominator * 100.0);
    if (!d->geometry.horizontal_scale_numerator || !d->geometry.horizontal_scale_denominator ||
        !(size > 0) || !(scale > 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const double millionths = (double)extent / 4294967296.0 / (size * scale / 100.0) * 1e6;
    if (!(millionths < 1e15))
    {
        return LITRYN_ERROR_LIMIT;
    }
    *width = (int64_t)(millionths + 0.5);
    return LITRYN_OK;
}

/* The glyph a cluster's text is shown on: of an upright cluster, the one nearest its left; of a
 * turned one, its first. */
static size_t cluster_reader(const litryn_text_display_view *v, size_t page,
                             const litryn_text_display_cluster *c)
{
    const size_t first = c->geometry.first_glyph;
    const litryn_layout_unit left = c->geometry.inline_start < c->geometry.inline_end
                                        ? c->geometry.inline_start
                                        : c->geometry.inline_end;
    size_t best = first;
    litryn_u64 distance = UINT64_MAX;
    for (size_t g = first; g < v->draw_count && g - first < c->geometry.glyph_count; ++g)
    {
        const litryn_text_draw d = draw_on(v, page, g);
        const litryn_text_display_page_records *r = litryn_text_display_records_at(v, page);
        if (litryn_text_draw_style_turned(&r->styles[d.style - r->first_style]))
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

static litryn_result fonts_plan(writer *w, struct pdf_fonts *p, const litryn_text_display_view *v,
                                hb_font_t **fonts, size_t *tables, size_t slots)
{
    /* Each draw's cluster, and the text its cluster reads as on the glyph that shows it
     * (draw_reading holds it until the glyph's reading replaces it): the one standing nearest
     * the cluster's left, where its box starts, so a mark set back over the letter before does
     * not start it. */
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        p->draw_cluster[i] = UINT32_MAX;
        p->draw_reading[i] = NO_TEXT;
    }
    size_t page = 0;
    for (size_t c = 0; c < v->cluster_count; ++c)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, c, 0);
        const litryn_text_display_cluster cluster =
            litryn_text_display_page_cluster(r, c - r->first_cluster);
        const size_t first = cluster.geometry.first_glyph;
        for (size_t g = first; g < v->draw_count && g - first < cluster.geometry.glyph_count; ++g)
        {
            p->draw_cluster[g] = (litryn_u32)c;
        }
        if (first < v->draw_count && cluster.geometry.glyph_count && w->text_codes)
        {
            p->draw_reading[cluster_reader(v, page, &cluster)] = w->text_codes[c];
        }
    }
    /* The fonts, each shown glyph and each text it reads as, in draw order. */
    size_t *font_table = tables;
    size_t *glyph_table = tables + slots;
    size_t *reading_table = tables + 2 * slots;
    for (size_t k = 0; k < 3 * slots; ++k)
    {
        tables[k] = 0;
    }
    page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, i, 1);
        const litryn_text_draw d = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw_style *st = &r->styles[d.style - r->first_style];
        const litryn_u32 text = p->draw_reading[i];
        p->draw_reading[i] = NO_TEXT;
        if (st->materialized_size <= 0 || d.geometry.line >= v->line_count ||
            litryn_text_svg_pdf_scope_hidden(w, w->line_scope[d.geometry.line]))
        {
            continue;
        }
        const litryn_u64 face = d.geometry.face.value & FACE_OUTLINES;
        if (!litryn_font_face_id(face) || !fonts[litryn_font_face_id(face) - 1])
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t font = 0;
        size_t glyph = 0;
        size_t reading = 0;
        const pdf_font new_font = {.face = face};
        TRY(find(w, p, font_table, slots - 1, mix(face), same_font, &face, &p->fonts, &new_font,
                 &font));
        const size_t glyphs = p->glyphs.length;
        pdf_glyph new_glyph = {face, d.geometry.glyph, (litryn_u32)font, 0, 0, false, {0, 0, 0, 0}};
        TRY(find(w, p, glyph_table, slots - 1, mix(face ^ mix(d.geometry.glyph)), same_glyph,
                 &new_glyph, &p->glyphs, &new_glyph, &glyph));
        if (p->glyphs.length != glyphs)
        {
            TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(face) - 1], d.geometry.glyph,
                                           &glyph_at(p, glyph)->empty));
        }
        pdf_glyph *g = glyph_at(p, glyph);
        pdf_reading new_reading = {(litryn_u32)glyph, text, g->readings, NO_WIDTH};
        TRY(reading_width(w, v, page, p->draw_cluster[i], text, &d, st, &new_reading.width));
        TRY(find(w, p, reading_table, slots - 1,
                 mix(((litryn_u64)glyph << 32 ^ text) + mix((litryn_u64)new_reading.width)),
                 same_reading, &new_reading, &p->readings, &new_reading, &reading));
        g = glyph_at(p, glyph);
        if (reading + 1 == p->readings.length && reading_at(p, reading)->variant == g->readings)
        {
            ++g->readings;
            pdf_font *f = font_at(p, font);
            f->variants = g->readings > f->variants ? g->readings : f->variants;
        }
        p->draw_reading[i] = (litryn_u32)reading;
    }
    /* Each glyph's extent in its instance, for what may paint over what (pdf_draw_box). */
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        const litryn_u64 face = font_at(p, f)->face;
        hb_font_t *base = fonts[litryn_font_face_id(face) - 1];
        hb_font_t *instance = NULL;
        TRY(litryn_font_opentype_instance(base, face, &instance));
        for (size_t k = 0; k < p->glyphs.length; ++k)
        {
            pdf_glyph *g = glyph_at(p, k);
            hb_glyph_extents_t e = {0, 0, 0, 0};
            if (g->font != f || g->empty || !hb_font_get_glyph_extents(instance, g->glyph, &e))
            {
                continue;
            }
            const double x0 = e.x_bearing;
            const double x1 = (double)e.x_bearing + e.width;
            const double y0 = e.y_bearing;
            const double y1 = (double)e.y_bearing + e.height;
            g->box[0] = x0 < x1 ? x0 : x1;
            g->box[1] = y0 < y1 ? y0 : y1;
            g->box[2] = x0 < x1 ? x1 : x0;
            g->box[3] = y0 < y1 ? y1 : y0;
        }
        litryn_font_opentype_release(base, instance);
    }
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        pdf_font *font = font_at(p, f);
        font->first_resource = p->resource_count;
        p->resource_count += font->variants;
        TRY(font_subset(w, p, f, fonts));
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_fonts_plan(writer *w, const litryn_text_display_view *v,
                                             hb_font_t **fonts)
{
    struct pdf_fonts *p = NULL;
    TRY(plan_array(w, 1, sizeof(*p), _Alignof(struct pdf_fonts), (void **)&p));
    memset(p, 0, sizeof(*p));
    w->font_plan = p;
    TRY(litryn_vector_init(&p->fonts, w->bytes.allocator, sizeof(pdf_font), _Alignof(pdf_font)));
    TRY(litryn_vector_init(&p->glyphs, w->bytes.allocator, sizeof(pdf_glyph), _Alignof(pdf_glyph)));
    TRY(litryn_vector_init(&p->readings, w->bytes.allocator, sizeof(pdf_reading),
                           _Alignof(pdf_reading)));
    if (!v->draw_count)
    {
        return LITRYN_OK;
    }
    if (v->draw_count >= UINT32_MAX || v->cluster_count >= UINT32_MAX ||
        v->draw_count > SIZE_MAX / 8 / sizeof(size_t))
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(plan_array(w, v->draw_count, sizeof(litryn_u32), _Alignof(litryn_u32),
                   (void **)&p->draw_cluster));
    p->draw_count = v->draw_count;
    TRY(plan_array(w, v->draw_count, sizeof(litryn_u32), _Alignof(litryn_u32),
                   (void **)&p->draw_reading));
    /* Each table at least twice the draws, so at most half full. */
    size_t slots = 1;
    while (slots < v->draw_count * 2)
    {
        slots *= 2;
    }
    size_t *tables = NULL;
    TRY(plan_array(w, slots * 3, sizeof(size_t), _Alignof(size_t), (void **)&tables));
    const litryn_result r = fonts_plan(w, p, v, fonts, tables, slots);
    release_array(w, tables, slots * 3, sizeof(size_t), _Alignof(size_t));
    return r;
}

size_t litryn_text_svg_pdf_font_objects_count(const writer *w)
{
    const struct pdf_fonts *p = w->font_plan;
    return p ? p->fonts.length * 2 + p->resource_count * 3 : 0;
}

litryn_u32 litryn_text_svg_pdf_draw_cluster(const writer *w, size_t draw)
{
    const struct pdf_fonts *p = w->font_plan;
    return p && draw < p->draw_count ? p->draw_cluster[draw] : UINT32_MAX;
}

bool litryn_text_svg_pdf_draw_shown(const writer *w, size_t draw)
{
    const struct pdf_fonts *p = w->font_plan;
    return p && draw < p->draw_count && p->draw_reading[draw] != NO_TEXT;
}

bool litryn_text_svg_pdf_draw_reads(const writer *w, size_t draw)
{
    const struct pdf_fonts *p = w->font_plan;
    return litryn_text_svg_pdf_draw_shown(w, draw) &&
           reading_at(p, p->draw_reading[draw])->text != NO_TEXT;
}

litryn_result litryn_text_svg_pdf_draw_box(const writer *w, const litryn_text_display_view *v,
                                           size_t page, size_t draw, double box[4])
{
    const struct pdf_fonts *p = w->font_plan;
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
    const litryn_text_draw d = draw_on(v, page, draw);
    const litryn_text_draw_style st = style_on(v, page, d.style);
    double m[6];
    TRY(litryn_text_svg_transform(&d, &st, m));
    /* A stroke reaches past the outline by its miter, at most twice its width at limit 4. */
    const double room = 2.0 * (double)st.stroke_width / 4294967296.0;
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

/* The objects: each font's descriptor and program, then each resource's (each variant's) Type 0
 * dictionary, CIDFont and ToUnicode map. */
static size_t resource_object(const writer *w, size_t resource)
{
    return w->font_object_base + w->font_plan->fonts.length * 2 + resource * 3;
}

litryn_result litryn_text_svg_pdf_font_resources(writer *w)
{
    const struct pdf_fonts *p = w->font_plan;
    if (!p || !p->resource_count)
    {
        return LITRYN_OK;
    }
    TRY(literal(w, "/Font << "));
    for (size_t r = 0; r < p->resource_count; ++r)
    {
        TRY(literal(w, "/F"));
        TRY(integer(w, r));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_pdf_reference(w, resource_object(w, r)));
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
    const pdf_glyph *glyph = glyph_at(p, reading->glyph);
    return reading->width == NO_WIDTH ? font_at(p, glyph->font)->widths[glyph->code]
                                      : (double)reading->width / 1000.0;
}

/* Font f's variant `variant`: its Type 0 dictionary, its CIDFont with the widths its codes are
 * shown with, and its ToUnicode, each code to what it reads as, UTF-16BE (the empty string for a
 * cluster's glyph after its first). by_code: scratch, a reading per code. */
static litryn_result variant_objects(writer *w, size_t *offsets, size_t f, litryn_u32 variant,
                                     litryn_u32 *by_code)
{
    const struct pdf_fonts *p = w->font_plan;
    const pdf_font *font = font_at(p, f);
    for (litryn_u32 code = 0; code < font->codes; ++code)
    {
        by_code[code] = UINT32_MAX;
    }
    size_t count = 0;
    for (size_t k = 0; k < p->readings.length; ++k)
    {
        const pdf_reading *reading = reading_at(p, k);
        const pdf_glyph *glyph = glyph_at(p, reading->glyph);
        if (glyph->font == f && reading->variant == variant)
        {
            by_code[glyph->code] = (litryn_u32)k;
            ++count;
        }
    }
    const size_t id = resource_object(w, font->first_resource + variant);
    TRY(litryn_text_svg_pdf_object(w, offsets, id));
    TRY(literal(w, "<< /Type /Font /Subtype /Type0 /BaseFont /"));
    TRY(literal(w, font->name));
    TRY(literal(w, " /Encoding /Identity-H /DescendantFonts ["));
    TRY(litryn_text_svg_pdf_reference(w, id + 1));
    TRY(literal(w, "] /ToUnicode "));
    TRY(litryn_text_svg_pdf_reference(w, id + 2));
    TRY(literal(w, ">>\nendobj\n"));
    TRY(litryn_text_svg_pdf_object(w, offsets, id + 1));
    TRY(literal(w, font->cff ? "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /"
                             : "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /"));
    TRY(literal(w, font->name));
    TRY(literal(w, " /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> "
                   "/FontDescriptor "));
    TRY(litryn_text_svg_pdf_reference(w, w->font_object_base + f * 2));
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
    TRY(litryn_text_svg_pdf_object(w, offsets, id + 2));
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
        const pdf_text_entry *e = text == NO_TEXT ? NULL : &w->text_entries[text];
        for (size_t at = 0; e && at < e->length;)
        {
            litryn_u32 value = 0;
            at += litryn_text_svg_utf8_scalar(e->text + at, e->length - at, &value);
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
    return litryn_text_svg_pdf_body_end(w, offsets);
}

/* Font f's descriptor and program. */
static litryn_result font_objects(writer *w, size_t *offsets, size_t f)
{
    const struct pdf_fonts *p = w->font_plan;
    const pdf_font *font = font_at(p, f);
    const size_t id = w->font_object_base + f * 2;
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
    TRY(litryn_text_svg_pdf_object(w, offsets, id));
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
    TRY(litryn_text_svg_pdf_object(w, offsets, id + 1));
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

litryn_result litryn_text_svg_pdf_font_objects(writer *w, size_t *offsets)
{
    const struct pdf_fonts *p = w->font_plan;
    if (!p || !p->fonts.length)
    {
        return LITRYN_OK;
    }
    size_t most = 0;
    for (size_t f = 0; f < p->fonts.length; ++f)
    {
        TRY(font_objects(w, offsets, f));
        most = font_at(p, f)->codes > most ? font_at(p, f)->codes : most;
    }
    litryn_u32 *by_code = NULL;
    TRY(plan_array(w, most, sizeof(litryn_u32), _Alignof(litryn_u32), (void **)&by_code));
    litryn_result r = LITRYN_OK;
    for (size_t f = 0; r == LITRYN_OK && f < p->fonts.length; ++f)
    {
        for (litryn_u32 variant = 0; r == LITRYN_OK && variant < font_at(p, f)->variants; ++variant)
        {
            r = variant_objects(w, offsets, f, variant, by_code);
        }
    }
    release_array(w, by_code, most, sizeof(litryn_u32), _Alignof(litryn_u32));
    return r;
}

/* Close what is open in the current text object: the string, then the TJ array. */
static litryn_result flush(writer *w, pdf_show *s)
{
    TRY(literal(w, s->hex ? ">" : ""));
    TRY(literal(w, s->array ? "]TJ\n" : ""));
    s->hex = s->array = false;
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
    TRY(flush(w, s));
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
    const bool stroke = litryn_text_svg_text_overprints(st->stroke_color, &st->stroke_ink);
    return fill && stroke ? OVERPRINT_BOTH
           : fill         ? OVERPRINT_FILL
           : stroke       ? OVERPRINT_STROKE
                          : OVERPRINT_NONE;
}

litryn_result litryn_text_svg_pdf_show(writer *w, pdf_show *s, const litryn_text_display_view *v,
                                       size_t page, size_t i, hb_font_t **fonts,
                                       hb_draw_funcs_t *draw_funcs)
{
    const struct pdf_fonts *p = w->font_plan;
    if (!litryn_text_svg_pdf_draw_shown(w, i))
    {
        return LITRYN_OK;
    }
    const litryn_text_draw d = draw_on(v, page, i);
    const litryn_text_draw_style st = style_on(v, page, d.style);
    const pdf_reading *reading = reading_at(p, p->draw_reading[i]);
    const pdf_glyph *glyph = glyph_at(p, reading->glyph);
    const pdf_font *font = font_at(p, glyph->font);
    const size_t resource = font->first_resource + reading->variant;
    const bool stroked = st.stroke_width != 0;
    size_t block = BLOCK_FILL;
    size_t shade = 0;
    unsigned overprint = overprint_of(&st, stroked && !st.gradient);
    const bool inked = !glyph->empty;
    if (st.gradient)
    {
        TRY(litryn_text_svg_text_shade_find(w, v, st.gradient, d.geometry.line, &shade));
        block = inked || (s->block == BLOCK_GRADIENT && s->shade == shade) ? BLOCK_GRADIENT
                                                                           : BLOCK_INVISIBLE;
        overprint = block == BLOCK_INVISIBLE                             ? OVERPRINT_NONE
                    : litryn_text_svg_text_overprints(st.color, &st.ink) ? OVERPRINT_BOTH
                                                                         : OVERPRINT_NONE;
    }
    /* A glyph that paints nothing shows in whatever text object is open. */
    const bool joins = !inked && s->block != SIZE_MAX;
    if (!joins && (s->block != block || s->shade != shade || s->overprint != overprint))
    {
        static const char *const states[] = {"", "/ov gs\n", "/ovf gs\n", "/ovs gs\n"};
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
        (st.color != s->color || memcmp(&st.ink, &s->ink, sizeof(st.ink)) != 0))
    {
        TRY(flush(w, s));
        TRY(st.color ? litryn_text_svg_pdf_color(w, st.color, &st.ink, false)
                     : litryn_text_svg_pdf_color(w, 0, &litryn_text_svg_black_ink, false));
        s->color = st.color;
        s->ink = st.ink;
    }
    const unsigned char mode = joins ? s->mode : block == BLOCK_FILL ? (stroked ? 2 : 0) : s->mode;
    if (!joins && block == BLOCK_FILL && stroked &&
        (!s->stroked || st.stroke_color != s->stroke_color ||
         memcmp(&st.stroke_ink, &s->stroke_ink, sizeof(st.stroke_ink)) != 0 ||
         st.stroke_width != s->stroke_width || st.stroke_join != s->join))
    {
        /* Its pen in user space, as a text-stroke's is whatever the glyph's scale or turn. */
        TRY(flush(w, s));
        TRY(litryn_text_svg_pdf_color(w, st.stroke_color, &st.stroke_ink, true));
        TRY(number(w, (double)st.stroke_width / 4294967296.0));
        TRY(literal(w, " w "));
        TRY(integer(w, st.stroke_join));
        TRY(literal(w, " j 4 M\n"));
        s->stroked = true;
        s->stroke_color = st.stroke_color;
        s->stroke_ink = st.stroke_ink;
        s->stroke_width = st.stroke_width;
        s->join = st.stroke_join;
    }
    if (mode != s->mode)
    {
        TRY(flush(w, s));
        TRY(integer(w, mode));
        TRY(literal(w, " Tr\n"));
        s->mode = mode;
    }
    const double size = written((double)st.materialized_size / 4294967296.0);
    if (resource != s->resource || size != s->size)
    {
        TRY(flush(w, s));
        TRY(literal(w, "/F"));
        TRY(integer(w, resource));
        TRY(literal(w, " "));
        TRY(number(w, size));
        TRY(literal(w, " Tf\n"));
        s->resource = resource;
        s->size = size;
    }
    const litryn_glyph_geometry_glyph *g = &d.geometry;
    if (!g->horizontal_scale_numerator || !g->horizontal_scale_denominator || size <= 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Its expansion (OUTPUT "PDF fonts"): the horizontal scale, the glyph's alone. */
    const double scale = written((double)g->horizontal_scale_numerator /
                                 (double)g->horizontal_scale_denominator * 100.0);
    if (scale != s->scale)
    {
        TRY(flush(w, s));
        TRY(number(w, scale));
        TRY(literal(w, " Tz\n"));
        s->scale = scale;
    }
    int64_t axes[4] = {0, 0, 0, 0};
    litryn_result mapped = LITRYN_OK;
    const bool matrix = litryn_text_draw_style_matrix(&st, axes, &mapped);
    TRY(mapped);
    const bool turned = litryn_text_draw_style_turned(&st);
    const litryn_u32 cluster = p->draw_cluster[i];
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
        TRY(flush(w, s));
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
            TRY(flush(w, s));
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
            TRY(literal(w, s->array ? "" : "["));
            TRY(literal(w, s->hex ? ">" : ""));
            TRY(show_number(w, adjust));
            s->array = true;
            s->hex = false;
            s->x -= (double)adjust / 1000.0 * unit;
        }
    }
    if (s->span_wanted && !s->span_open)
    {
        TRY(flush(w, s));
        TRY(literal(w, "/Span << /ActualText "));
        TRY(litryn_text_svg_pdf_text_string(w, s->span_text, s->span_length));
        TRY(literal(w, " >> BDC\n"));
        s->span_open = true;
    }
    TRY(literal(w, s->array ? "" : "["));
    TRY(literal(w, s->hex ? "" : "<"));
    s->array = s->hex = true;
    TRY(hex(w, glyph->code, 4));
    s->x += reading_advance(p, reading) * unit;
    s->cluster = cluster;
    if (block == BLOCK_GRADIENT && stroked)
    {
        /* Gradient text's stroke: its outline stroked over the shade, as a path (OUTPUT "PDF
         * fonts"), once the shade has filled. */
        bool outlined = false;
        TRY(glyph_stroked(fonts, &d, &st, &outlined));
        if (outlined)
        {
            double transform[6];
            TRY(litryn_text_svg_transform(&d, &st, transform));
            TRY(show_close(w, s));
            TRY(literal(w, litryn_text_svg_text_overprints(st.stroke_color, &st.stroke_ink)
                               ? "q /ov gs "
                               : "q "));
            TRY(litryn_text_svg_pdf_color(w, st.stroke_color, &st.stroke_ink, true));
            TRY(litryn_text_svg_glyph_stroke_path(w, fonts, draw_funcs, &d, transform));
            TRY(number(w, (double)st.stroke_width / 4294967296.0));
            TRY(literal(w, " w "));
            TRY(integer(w, st.stroke_join));
            TRY(literal(w, " j 4 M S Q\n"));
        }
    }
    return LITRYN_OK;
}
