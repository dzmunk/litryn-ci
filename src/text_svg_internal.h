/* What the writers share: the writer, its numbers and the paint vocabulary several use. */
#ifndef LITRYN_TEXT_SVG_INTERNAL_H
#define LITRYN_TEXT_SVG_INTERNAL_H

#include "deflate.h"
#include "font_opentype_internal.h"
#include "pdf.h"
#include "text_svg.h"
#include <hb.h>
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

/* The blend modes' names, in litryn_text_svg_scope.blend order: CSS's, and PDF's (ISO 32000-1
 * 11.3.5), which define each the same way. */
#define BLEND_MODES 16u

/* Room a form's /BBox or a mask's region leaves past what it bounds in page space, an inch
 * (pdf_bbox, scope_regions). */
#define FORM_ROOM 1.0

litryn_result litryn_text_svg_append(writer *w, const char *s, size_t n);

void litryn_text_svg_gradient_geometry(const litryn_text_svg_graphic *g, double out[6]);

size_t litryn_text_svg_scope_forms(const litryn_text_svg_graphic *graphics, size_t count);

litryn_result litryn_text_svg_scope_regions(const writer *w, const litryn_text_display_view *v,
                                            size_t first, size_t end, size_t *masks,
                                            double *regions, size_t region_count);

void litryn_text_svg_mask_regions_release(writer *w);

litryn_result litryn_text_svg_ink_components(writer *w, const litryn_ink *ink);

litryn_result litryn_text_svg_pdf_color(writer *w, litryn_u32 rgb, const litryn_ink *ink,
                                        bool stroke);

litryn_result litryn_text_svg_pdf_fill(writer *w, litryn_u32 color, const litryn_ink *ink);

litryn_result litryn_text_svg_glyph_stroke_path(writer *w, hb_font_t **fonts, hb_draw_funcs_t *draw,
                                                const litryn_text_draw *d,
                                                const double transform[6]);

litryn_result litryn_text_svg_text_shade_find(writer *w, const litryn_text_display_view *v,
                                              litryn_u32 index, size_t line, size_t *out);

litryn_result litryn_text_svg_rules_through(writer *w, const litryn_text_display_view *v,
                                            hb_font_t **fonts, size_t page, size_t line,
                                            size_t *next);

litryn_result litryn_text_svg_emit(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw, entry *entries, size_t slots);

litryn_result litryn_text_svg_pdf_numbers(writer *w, const double *values, size_t count);

size_t litryn_text_svg_page_masks(const litryn_text_svg_graphic *graphics, size_t count);

litryn_result litryn_text_svg_pdf_image_index(writer *w);

void litryn_text_svg_pdf_image_index_release(writer *w);

litryn_result litryn_text_svg_emit_pdf(writer *w, const litryn_text_display_view *v,
                                       hb_font_t **fonts, hb_draw_funcs_t *draw, entry *entries,
                                       size_t slots, const litryn_text_svg_page_extent *bleed);

static inline litryn_result literal(writer *w, const char *s)
{
    return litryn_text_svg_append(w, s, strlen(s));
}

/* The decimal digits of n, written backwards to end two at a time; returns their start. */
static inline char *decimal(char *end, litryn_u64 n)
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

static inline litryn_result integer(writer *w, litryn_u64 n)
{
    char b[20]; /* UINT64_MAX has twenty decimal digits. */
    const char *begin = decimal(b + sizeof(b), n);
    return litryn_text_svg_append(w, begin, (size_t)(b + sizeof(b) - begin));
}

static inline litryn_result signed_integer(writer *w, int64_t n)
{
    if (n < 0)
    {
        TRY(literal(w, "-"));
        return integer(w, (litryn_u64)(-(n + 1)) + 1);
    }
    return integer(w, (litryn_u64)n);
}

/* PDF's shortest form of a decimal with no exponent and no trailing zeros: without a whole part
 * of zero ("0.5" as ".5", "-0.5" as "-.5"; ISO 32000-1 7.3.3). */
static inline size_t pdf_short(char *text, size_t length)
{
    const size_t sign = length && text[0] == '-';
    if (length >= sign + 2 && text[sign] == '0' && text[sign + 1] == '.')
    {
        memmove(text + sign, text + sign + 1, length - sign - 1);
        --length;
    }
    return length;
}

static inline litryn_result number(writer *w, double n)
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
    return litryn_text_svg_append(w, result.bytes, result.length);
}

/* Point (x, y), written in a form's outline, widens the box gathered for its /BBox. */
static inline void bound(writer *w, double x, double y)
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

static inline size_t slot(entry *entries, size_t count, litryn_u64 face, litryn_u32 glyph)
{
    size_t at = (size_t)((face * UINT64_C(11400714819323198485)) ^ glyph) & (count - 1);
    while (entries[at].face && (entries[at].face != face || entries[at].glyph != glyph))
    {
        at = (at + 1) & (count - 1);
    }
    return at;
}

/* Whether a radial gradient's geometry (litryn_text_svg_gradient_geometry's) is a circle: its radii
 * (r, 0) and (0, r). Only a placed SVG's can be an ellipse; a circle is written without a map. */
static inline bool radial_round(const double geometry[6])
{
    return geometry[3] == 0 && geometry[4] == 0 && geometry[2] == geometry[5];
}

static inline double gradient_at(const litryn_text_svg_gradient *gradient, size_t i)
{
    return (double)gradient->stops[i].at.numerator / (double)gradient->stops[i].at.denominator;
}

/* Channel `c` (red, green, blue) of a stop's sRGB. */
static inline unsigned stop_channel(const litryn_gradient_stop *stop, size_t c)
{
    return stop->rgb >> (16 - 8 * c) & 0xffu;
}

/* A file's pixels: a JPEG's, PNG's or TIFF's. */
static inline bool pixel_file(const litryn_text_svg_image *im)
{
    return im->format == LITRYN_TEXT_SVG_JPEG || im->format == LITRYN_TEXT_SVG_PNG ||
           im->format == LITRYN_TEXT_SVG_TIFF;
}

/* A scope PDF paints as a transparency group: a mask, an opacity, a blend, or the isolation SVG
 * gives a clipped group with a blend inside. */
static inline bool scope_group(const litryn_text_svg_scope *scope)
{
    return scope->mask || scope->opacity != LITRYN_AFFINE_ONE || scope->blend || scope->isolated;
}

/* The rectangle an outside stroke's clip starts from (LANGUAGE §5): the outline's extent
 * widened by four widths on every side, beyond the miter of a stroke twice as wide at limit 4. */
static inline void stroke_room(const litryn_text_svg_graphic *g, litryn_path_segment out[5])
{
    const int64_t room = 4 * g->stroke;
    (void)litryn_path_rectangle_segments(g->left - room, g->top - room, g->right + room,
                                         g->bottom + room, out);
}

/* Glyph `glyph` of face value `face` drawn through `draw`, a variable face's instance at its
 * coordinates (font_resources.h); *status is the instance's opening. */
static inline bool draw_face_glyph(hb_font_t *const *fonts, litryn_u64 face, litryn_u32 glyph,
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
static inline litryn_result glyph_stroked(hb_font_t **fonts, const litryn_text_draw *d,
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

/* Whether glyph d is drawn at all: a space has no outline, and in a gradient fills nothing. */
static inline litryn_result glyph_inked(hb_font_t **fonts, const litryn_text_draw *d, bool *inked)
{
    bool empty = false;
    TRY(litryn_font_opentype_empty(fonts[litryn_font_face_id(d->geometry.face.value) - 1],
                                   d->geometry.glyph, &empty));
    *inked = !empty;
    return LITRYN_OK;
}

/* Draw i, cluster i and style i of a display, on page p: read through the page's records. */
static inline litryn_text_draw draw_on(const litryn_text_display_view *v, size_t p, size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return litryn_text_display_page_draw(r, i - r->first_draw);
}

static inline litryn_text_display_cluster cluster_on(const litryn_text_display_view *v, size_t p,
                                                     size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return litryn_text_display_page_cluster(r, i - r->first_cluster);
}

static inline litryn_text_draw_style style_on(const litryn_text_display_view *v, size_t p, size_t i)
{
    const litryn_text_display_page_records *r = &v->page_records[p];
    return r->styles[i - r->first_style];
}

/* Whether a record strokes in a gradient (LANGUAGE §5): a line's, or an outline's stroke. */
static inline bool gradient_stroke(const litryn_text_svg_graphic *g)
{
    return g->op == LITRYN_TEXT_SVG_PAINT && g->gradient.count && (g->line || g->outlined) &&
           !g->image.encoded;
}

#endif
