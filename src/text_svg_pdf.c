/* PDF output: streams, images, paint, text, structure, outlines, links and PDF/X-4. */
#include "deflate.h"
#include "effect_raster.h"
#include "font_opentype_internal.h"
#include "icc.h"
#include "jpeg.h"
#include "pdf.h"
#include "png_header.h"
#include "resource_digest.h"
#include "srgb_profile.h"
#include "text_svg_internal.h"
#include "tiff.h"
#include "turn_map.h"
#include <hb.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Gathering the points a form's outline writes starts from the empty box. */
static void bound_begin(writer *w)
{
    w->bounding = true;
    w->bounds[0] = w->bounds[1] = INFINITY;
    w->bounds[2] = w->bounds[3] = -INFINITY;
}

static const char *const pdf_blends[BLEND_MODES] = {
    "Normal",     "Multiply",   "Screen",    "Overlay",   "Darken",     "Lighten",
    "ColorDodge", "ColorBurn",  "HardLight", "SoftLight", "Difference", "Exclusion",
    "Hue",        "Saturation", "Color",     "Luminosity"};

/* The one colour space transparency blends in (OUTPUT, Print colour): DeviceCMYK, as
 * the output intent characterises it, when the document has a CMYK profile, so K100 text on a
 * page that blends stays K alone; otherwise DeviceRGB, as SVG and the preview blend. A page that
 * blends and every isolated group not left to its parent's space take it. */
static const char *pdf_blend_space(const writer *w)
{
    return w->file->profile_object ? "/DeviceCMYK" : "/DeviceRGB";
}

/* The built-in black (LANGUAGE §5): K100, what text with no colour is in. */
const litryn_ink litryn_text_svg_black_ink = {.space = LITRYN_INK_CMYK,
                                              .flags = LITRYN_INK_BLACK,
                                              .value = {0, 0, 0, LITRYN_INK_ONE}};

/* Whether text in a colour overprints its fill (LANGUAGE §5): as its `overprint` says where
 * written (folded into its ink by typography), else in the built-in black, by default or named. */
bool litryn_text_svg_text_overprints(litryn_u32 color, const litryn_ink *ink)
{
    return (ink->flags & LITRYN_INK_OVERPRINT) ||
           (!(ink->flags & LITRYN_INK_KNOCKOUT) && (!color || (ink->flags & LITRYN_INK_BLACK)));
}

/* ---- File structure (OUTPUT "PDF file structure") ----
 * Each object that is not a stream goes into an object stream (ISO 32000-1 7.5.7): when the next
 * object starts, the value just written (its bytes between "N 0 obj\n" and "endobj\n") moves from
 * the file to the object stream being gathered. Every PDF_PACK_OBJECTS of them are written as one
 * object stream where the last of them stood, so what is gathered stays bounded however long the
 * document. Streams stay where they are written.
 * The cross-reference stream (7.5.8) after the last object finds each object, by its offset or by
 * its object stream and index there. */
static litryn_result pdf_body_begin(writer *w);
static litryn_result pdf_body_hold(writer *w);
static litryn_result pdf_generated(writer *w, size_t length_id, const unsigned char *data,
                                   size_t count);
static void pdf_swap_vector(writer *w, litryn_vector *parked);

static size_t decimal_digits(size_t n)
{
    size_t digits = 1;
    for (; n >= 10; n /= 10)
    {
        ++digits;
    }
    return digits;
}

/* The numbers of `count` objects one after another, which are then written each once; *first the
 * first's. */
static litryn_result pdf_take(writer *w, size_t count, size_t *first)
{
    litryn_vector *objects = &w->file->objects;
    *first = objects->length;
    TRY(litryn_text_svg_pdf_room(w, objects, count));
    memset((pdf_place *)objects->data + objects->length, 0, count * sizeof(pdf_place));
    objects->length += count;
    return LITRYN_OK;
}

static pdf_place *pdf_place_of(const writer *w, size_t id)
{
    return &((pdf_place *)w->file->objects.data)[id];
}

/* One link annotation being measured: what of one line it covers, in that line's own coordinates.
 */
typedef struct pdf_fragment
{
    size_t link, line;
    litryn_layout_unit left, right;
    /* On a turned table cell's line, how its first cluster stands turned: the cell's lines turn
     * as one block (a whole number of quarter turns), so the fragment's box turns with it. */
    bool turned;
    litryn_glyph_turn turn;
} pdf_fragment;

/* One bookmark: its heading's element, and its place among the others, each an index into the
 * bookmarks or SIZE_MAX. */
typedef struct pdf_mark
{
    size_t tag;
    size_t parent, first, last, next, previous, descendants;
} pdf_mark;

/* One entry of an element's /K, by reading position. */
typedef struct pdf_kid
{
    size_t key, index;
    unsigned char kind; /* 0 content item, 1 element, 2 annotation. */
} pdf_kid;

/* The numbers of the objects written once every page is, zero for what the file has not. */
typedef struct pdf_ends
{
    size_t structure, destinations, outlines, mathml, info, metadata;
} pdf_ends;

static litryn_result pdf_object(writer *w, size_t id);

/* The values gathered, as one object stream: N pairs of object number and offset from /First,
 * then the values. */
static litryn_result pdf_pack_flush(writer *w)
{
    pdf_pack *k = &w->file->pack;
    if (!k->gathered)
    {
        return LITRYN_OK;
    }
    size_t first = 0;
    for (size_t i = 0; i < k->gathered; ++i)
    {
        first += decimal_digits(k->ids[i]) + decimal_digits(i ? k->ends[i - 1] : 0) + 2;
    }
    TRY(pdf_object(w, k->stream));
    k->stream = 0;
    TRY(literal(w, "<< /Type /ObjStm /N "));
    TRY(integer(w, k->gathered));
    TRY(literal(w, " /First "));
    TRY(integer(w, first));
    TRY(literal(w, " "));
    TRY(pdf_body_begin(w));
    for (size_t i = 0; i < k->gathered; ++i)
    {
        TRY(integer(w, k->ids[i]));
        TRY(literal(w, " "));
        TRY(integer(w, i ? k->ends[i - 1] : 0));
        TRY(literal(w, " "));
    }
    TRY(litryn_text_svg_append(w, k->values.data, k->values.length));
    TRY(pdf_body_hold(w));
    k->gathered = 0;
    k->values.length = 0;
    return pdf_generated(w, 0, w->body.data, w->body.length);
}

/* The object being written is complete: one that is not a stream, while packing, moves into the
 * object stream being gathered. */
static litryn_result pdf_pack_close(writer *w)
{
    pdf_pack *k = &w->file->pack;
    const size_t id = k->open;
    k->open = 0;
    if (!id || !k->packing || k->open_stream)
    {
        return LITRYN_OK;
    }
    static const char end[] = "endobj\n";
    const size_t offset = pdf_place_of(w, id)->offset;
    const size_t start = offset + decimal_digits(id) + sizeof(" 0 obj\n") - 1;
    const char *bytes = w->bytes.data;
    if (w->bytes.length < start + sizeof(end) - 1 ||
        memcmp(bytes + w->bytes.length - (sizeof(end) - 1), end, sizeof(end) - 1))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t length = w->bytes.length - (sizeof(end) - 1) - start;
    pdf_swap_vector(w, &k->values);
    w->staging = true;
    const litryn_result moved = litryn_text_svg_append(w, bytes + start, length);
    w->staging = false;
    pdf_swap_vector(w, &k->values);
    TRY(moved);
    w->bytes.length = offset;
    if (!k->stream)
    {
        TRY(pdf_take(w, 1, &k->stream));
    }
    *pdf_place_of(w, id) = (pdf_place){.stream = k->stream, .index = k->gathered};
    k->ids[k->gathered] = id;
    k->ends[k->gathered++] = k->values.length;
    return k->gathered == PDF_PACK_OBJECTS ? pdf_pack_flush(w) : LITRYN_OK;
}

/* Packing ends: what is gathered is written, and every later object stays in place. */
static litryn_result pdf_pack_end(writer *w)
{
    TRY(pdf_pack_close(w));
    TRY(pdf_pack_flush(w));
    w->file->pack.packing = false;
    return LITRYN_OK;
}

/* The keyword that makes the object being written a stream, which stays in place. */
static litryn_result pdf_stream_open(writer *w, const char *keyword)
{
    w->file->pack.open_stream = true;
    return literal(w, keyword);
}

/* PDF 1.7 uses the native paint projection, not an SVG/HTML parser. Object
 * numbers and byte offsets are local to this export; no timestamps or source
 * strings enter the file. */
static litryn_result pdf_object(writer *w, size_t id)
{
    TRY(pdf_pack_close(w));
    pdf_place_of(w, id)->offset = w->bytes.length;
    w->file->pack.open = id;
    w->file->pack.open_stream = false;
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

/* The first objects, written last: the catalogue, the page tree and the resources every page and
 * form shares. Each page's three follow: itself, its content and that one's length. */
enum
{
    PDF_CATALOG = 1,
    PDF_PAGE_TREE,
    PDF_RESOURCES,
    PDF_FIRST_PAGE
};

static size_t pdf_page_object(size_t page)
{
    return PDF_FIRST_PAGE + page * 3;
}

/* An sRGB colour space written in place: DeviceRGB, or in PDF/X-4 the ICC sRGB profile. */
static litryn_result pdf_rgb_space(writer *w)
{
    if (!w->pdfx)
    {
        return literal(w, "/DeviceRGB");
    }
    TRY(literal(w, "[/ICCBased "));
    TRY(pdf_reference(w, w->file->srgb_object));
    return literal(w, "]");
}

/* An image's /Interpolate: never true in PDF/X-4, which forbids it. */
static const char *pdf_interpolate(const writer *w, bool smooth)
{
    return smooth && !w->pdfx ? " /Interpolate true /Length " : " /Interpolate false /Length ";
}

static litryn_result pdf_stream_end(writer *w, size_t length_id, size_t start)
{
    const size_t count = w->bytes.length - start;
    TRY(literal(w, "\nendstream\nendobj\n"));
    TRY(pdf_object(w, length_id));
    TRY(integer(w, count));
    return literal(w, "\nendobj\n");
}

/* ---- Generated streams (OUTPUT, "PDF output size") ----
 * Each stream the writer makes itself (page contents, forms, font programs, ToUnicode maps,
 * embedded profiles, MathML) is written whole into the body, then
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

/* What is written next goes aside into `list`, of the file's, until pdf_aside_end, whatever comes
 * of it. */
typedef struct pdf_aside
{
    litryn_vector *list;
    bool staging;
} pdf_aside;

static pdf_aside pdf_aside_begin(writer *w, litryn_vector *list)
{
    const pdf_aside aside = {list, w->staging};
    pdf_swap_vector(w, list);
    w->staging = true;
    return aside;
}

static litryn_result pdf_aside_end(writer *w, const pdf_aside *aside, litryn_result r)
{
    w->staging = aside->staging;
    pdf_swap_vector(w, aside->list);
    return r;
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
    return litryn_text_svg_append(q->w, (const char *)bytes, count);
}

/* A generated stream's data, after its dictionary's other entries: /Filter when it compresses,
 * /Length (a reference to object length_id, or written in place when length_id is zero), the
 * data, and its length object. */
/* `data` compressed into w->deflated while shorter than `limit`; *larger when it is not. */
static litryn_result pdf_deflate_data(writer *w, const unsigned char *data, size_t count,
                                      size_t limit, bool *larger)
{
    TRY(pdf_deflater(w, count));
    w->deflated.length = 0;
    pdf_swap_vector(w, &w->deflated);
    w->staging = true;
    pdf_squeeze q = {w, limit, false};
    const litryn_result made =
        litryn_deflate_write(w->deflate, data, count, true, pdf_squeeze_sink, &q);
    w->staging = false;
    pdf_swap_vector(w, &w->deflated);
    *larger = q.larger;
    return made;
}

static litryn_result pdf_generated(writer *w, size_t length_id, const unsigned char *data,
                                   size_t count)
{
    static const char filter[] = "/Filter /FlateDecode ";
    bool compressed = false;
    if (!w->limits.uncompressed && count > sizeof(filter) - 1)
    {
        bool larger = false;
        const litryn_result made =
            pdf_deflate_data(w, data, count, count - (sizeof(filter) - 1), &larger);
        if (made != LITRYN_OK && !larger)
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    TRY(litryn_text_svg_append(w, (const char *)bytes, length));
    TRY(literal(w, "\nendstream\nendobj\n"));
    if (length_id)
    {
        TRY(pdf_object(w, length_id));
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

static litryn_result pdf_body_end(writer *w, size_t length_id)
{
    TRY(pdf_body_hold(w));
    return pdf_generated(w, length_id, w->body.data, w->body.length);
}

/* The cross-reference stream (ISO 32000-1 7.5.8), the last object, its dictionary the trailer: a
 * row per object number of a type byte, a field `width` bytes wide and a two-byte one, each
 * big-endian. Type 0 is object 0, the free list's head (next 0, generation 65535); type 1 an
 * object in place (its offset, generation 0); type 2 a packed one (its object stream, its index
 * there). Compressed, each row is PNG's Up of the row above (/Predictor 12), which leaves the
 * climbing offsets and indexes small differences; uncompressed, the rows as they are. `id` is
 * PDF/X-4's file identifier, NULL for none. */
static litryn_result pdf_xref_stream(writer *w, size_t info, const unsigned char *id)
{
    size_t self = 0;
    TRY(pdf_take(w, 1, &self));
    TRY(pdf_object(w, self));
    const size_t size = self + 1;
    size_t most = 0;
    for (size_t i = 1; i < size; ++i)
    {
        const pdf_place *place = pdf_place_of(w, i);
        const size_t value = place->stream ? place->stream : place->offset;
        if (!value)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Numbered and never written. */
        }
        most = value > most ? value : most;
    }
    size_t width = 1;
    while (width < sizeof(size_t) && most >> (8 * width))
    {
        ++width;
    }
    const size_t columns = width + 3;
    TRY(literal(w, "<< /Type /XRef /Size "));
    TRY(integer(w, size));
    TRY(literal(w, " /W [1 "));
    TRY(integer(w, width));
    TRY(literal(w, " 2] /Root 1 0 R "));
    if (info)
    {
        TRY(literal(w, "/Info "));
        TRY(pdf_reference(w, info));
    }
    if (id)
    {
        /* The file identifier X-4 requires: the digest of what precedes its metadata, twice. */
        static const char hex[] = "0123456789abcdef";
        char text[32];
        for (size_t i = 0; i < 16; ++i)
        {
            text[2 * i] = hex[id[i] >> 4];
            text[2 * i + 1] = hex[id[i] & 15];
        }
        TRY(literal(w, "/ID [<"));
        TRY(litryn_text_svg_append(w, text, 32));
        TRY(literal(w, "> <"));
        TRY(litryn_text_svg_append(w, text, 32));
        TRY(literal(w, ">] "));
    }
    const bool predicted = !w->limits.uncompressed;
    TRY(pdf_body_begin(w));
    unsigned char row[3 + sizeof(size_t)];
    unsigned char above[3 + sizeof(size_t)] = {0};
    unsigned char out[4 + sizeof(size_t)];
    for (size_t i = 0; i < size; ++i)
    {
        const pdf_place *place = pdf_place_of(w, i);
        const size_t field = place->stream ? place->stream : place->offset;
        const size_t index = !i ? 0xffffu : place->index;
        row[0] = !i ? 0 : place->stream ? 2 : 1;
        for (size_t b = 0; b < width; ++b)
        {
            row[1 + b] = (unsigned char)(field >> (8 * (width - 1 - b)));
        }
        row[1 + width] = (unsigned char)(index >> 8);
        row[2 + width] = (unsigned char)index;
        out[0] = 2; /* PNG's Up. */
        for (size_t c = 0; c < columns; ++c)
        {
            out[1 + c] = (unsigned char)(row[c] - above[c]);
            above[c] = row[c];
        }
        TRY(predicted ? litryn_text_svg_append(w, (const char *)out, columns + 1)
                      : litryn_text_svg_append(w, (const char *)row, columns));
    }
    TRY(pdf_body_hold(w));
    if (!predicted)
    {
        return pdf_generated(w, 0, w->body.data, w->body.length);
    }
    bool larger = false;
    TRY(pdf_deflate_data(w, w->body.data, w->body.length, SIZE_MAX, &larger));
    TRY(literal(w, "/Filter /FlateDecode /DecodeParms << /Columns "));
    TRY(integer(w, columns));
    TRY(literal(w, " /Predictor 12 >> /Length "));
    TRY(integer(w, w->deflated.length));
    TRY(pdf_stream_open(w, " >>\nstream\n"));
    TRY(litryn_text_svg_append(w, w->deflated.data, w->deflated.length));
    return literal(w, "\nendstream\nendobj\n");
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
    return litryn_text_svg_append(context, (const char *)bytes, count);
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
    unsigned char *above = rows;
    unsigned char *row = rows + length + 1;
    unsigned char *trial = row + length + 1;
    unsigned char *out = trial + length + 1;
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
static litryn_result pdf_tiff(writer *w, const litryn_text_svg_image *im, size_t profile,
                              size_t *object)
{
    litryn_tiff_header h;
    if (!tiff_record(im, &h))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool masked = h.alpha && !im->opaque;
    size_t id = 0;
    TRY(pdf_take(w, masked ? 4 : 2, &id));
    *object = id;
    static const char *const spaces[] = {"", "/DeviceGray", "", "", "/DeviceCMYK"};
    for (size_t plane = 0; plane < (masked ? 2u : 1u); ++plane)
    {
        const size_t at = id + 2 * plane;
        TRY(pdf_object(w, at));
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
        TRY(pdf_stream_open(w, ">>\nstream\n"));
        const size_t start = w->bytes.length;
        TRY(pdf_tiff_plane(w, im, &h, plane == 1));
        TRY(pdf_stream_end(w, at + 1, start));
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
static litryn_result pdf_image_profile(writer *w, size_t id, const litryn_text_svg_image *im)
{
    TRY(pdf_object(w, id));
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
            return pdf_generated(w, id + 1, im->encoded + im->colour.offset, im->colour.length);
        }
        TRY(literal(w, " /Filter /FlateDecode /Length "));
        TRY(pdf_reference(w, id + 1));
        TRY(pdf_stream_open(w, ">>\nstream\n"));
        const size_t start = w->bytes.length;
        TRY(litryn_text_svg_append(w, (const char *)im->encoded + im->colour.offset,
                                   im->colour.length));
        return pdf_stream_end(w, id + 1, start);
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
        TRY(litryn_text_svg_append(w, (const char *)parts.bytes[k], take));
        left -= take;
    }
    if (left)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return pdf_body_end(w, id + 1);
}

/* A PNG's gAMA (and cHRM) as a /CalGray or /CalRGB space: its white point, its decoding exponent
 * and, for colour, its primaries' matrix (image_colour.h). */
static litryn_result pdf_calibrated(writer *w, const litryn_image_colour *colour)
{
    const bool grey = colour->components == 1;
    TRY(literal(w, grey ? "[/CalGray << /WhitePoint [" : "[/CalRGB << /WhitePoint ["));
    TRY(litryn_text_svg_pdf_numbers(w, colour->white, 3));
    TRY(literal(w, "] /Gamma "));
    if (grey)
    {
        TRY(litryn_text_svg_pdf_numbers(w, &colour->gamma, 1));
    }
    else
    {
        const double gamma[3] = {colour->gamma, colour->gamma, colour->gamma};
        TRY(literal(w, "["));
        TRY(litryn_text_svg_pdf_numbers(w, gamma, 3));
        TRY(literal(w, "] /Matrix ["));
        TRY(litryn_text_svg_pdf_numbers(w, colour->matrix, 9));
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
    const double sx = matrix[0];
    const double sy = matrix[3];
    const double x = matrix[4];
    const double y = matrix[5];
    /* Zeros stay positive zeros, whose spelling has no sign. */
    matrix[0] = m[0] ? m[0] * sx : 0.0;
    matrix[1] = m[1] ? m[1] * sy : 0.0;
    matrix[2] = m[2] ? m[2] * sx : 0.0;
    matrix[3] = m[3] ? m[3] * sy : 0.0;
    matrix[4] = m[4] ? m[4] * sx + x : x;
    matrix[5] = m[5] ? m[5] * sy + y : y;
    return LITRYN_OK;
}

/* A path's points, x y pairs, each widening a form's gathered box (bound). */
static litryn_result pdf_points(writer *w, const double *values, size_t count)
{
    for (size_t i = 0; i + 1 < count; i += 2)
    {
        bound(w, values[i], values[i + 1]);
    }
    return litryn_text_svg_pdf_numbers(w, values, count);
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
 * parked stays charged to the storage budget, since litryn_text_svg_append() only sees the current
 * one. */
static void pdf_swap_stream(writer *w, size_t form)
{
    const litryn_vector held = w->bytes;
    w->bytes = w->forms[form - w->first_form];
    w->forms[form - w->first_form] = held;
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
        TRY(litryn_text_svg_pdf_numbers(w, m, 6));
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

static pdf_form *pdf_form_of(const writer *w, size_t form)
{
    return &((pdf_form *)w->file->forms.data)[form];
}

/* Graphics state `state`, a transparency group's: its opacity, its mask (one of the page's) and its
 * blend, as the shared resources name it. */
static litryn_result pdf_scope_entry(writer *w, const litryn_text_svg_scope *scope, size_t state)
{
    TRY(literal(w, "/gs"));
    TRY(integer(w, state));
    TRY(literal(w, " << /Type /ExtGState /ca "));
    TRY(number(w, (double)scope->opacity / 4294967296.0));
    TRY(literal(w, " /CA "));
    TRY(number(w, (double)scope->opacity / 4294967296.0));
    if (scope->mask)
    {
        if (scope->mask > w->page_mask_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        TRY(literal(w, " /SMask << /Type /Mask /S /Alpha /G "));
        TRY(pdf_reference(w, pdf_form_of(w, w->page_masks[scope->mask - 1])->object));
        TRY(literal(w, ">>"));
    }
    else
    {
        TRY(literal(w, " /SMask /None"));
    }
    if (scope->blend)
    {
        TRY(literal(w, " /BM /"));
        TRY(literal(w, pdf_blends[scope->blend]));
    }
    return literal(w, " >> ");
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
    const size_t state = w->file->state_count++;
    const pdf_aside aside = pdf_aside_begin(w, &w->file->states);
    TRY(pdf_aside_end(w, &aside, pdf_scope_entry(w, scope, state)));
    TRY(literal(w, "/gs"));
    TRY(integer(w, state));
    TRY(literal(w, " gs /f"));
    TRY(integer(w, form));
    TRY(literal(w, " Do\n"));
    return pdf_push_form(w, form);
}

static litryn_result pdf_operation(writer *w, const litryn_text_svg_graphic *g, size_t index);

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

/* An array of the pages written at a time (pdf_pages_release). */
static litryn_result pdf_plan_array(writer *w, size_t slot, size_t count, size_t width,
                                    size_t alignment, void **out)
{
    TRY(litryn_text_svg_pdf_array(w, count, width, alignment, out));
    w->plan_sizes[slot] = count * width;
    return LITRYN_OK;
}

static pdf_tag *pdf_tag_of(const writer *w, size_t tag)
{
    return &((pdf_tag *)w->file->tags.data)[tag];
}

static pdf_item *pdf_item_of(const writer *w, size_t item)
{
    return &((pdf_item *)w->file->items.data)[item];
}

/* Element `tag` of the file: the document's, then the page tree's pictures. */
static const litryn_text_svg_tag *pdf_element(const writer *w, size_t tag)
{
    const pdf_file *f = w->file;
    return tag < f->document_tags
               ? &w->structure->tags[tag]
               : &((const litryn_text_svg_tag *)f->pictures.data)[tag - f->document_tags];
}

/* Open a marked-content sequence that belongs to an element and record it, in whichever stream the
 * writer is in: a transparency form has its own MCIDs and its own /StructParents. */
static litryn_result pdf_mark_content(writer *w, size_t tag, size_t key)
{
    const litryn_text_svg_tag *t = pdf_element(w, tag);
    const size_t form = w->stream_depth ? w->stream_stack[w->stream_depth - 1] : SIZE_MAX;
    const size_t mcid = form == SIZE_MAX ? w->page_mcid++ : pdf_form_of(w, form)->mcids++;
    const size_t at = w->file->items.length;
    const pdf_item item = {tag, key, w->current_page, mcid, form, SIZE_MAX, SIZE_MAX};
    TRY(litryn_text_svg_pdf_push(w, &w->file->items, &item));
    pdf_tag *placed = pdf_tag_of(w, tag);
    *(placed->last_item == SIZE_MAX ? &placed->first_item
                                    : &pdf_item_of(w, placed->last_item)->next_of_tag) = at;
    placed->last_item = at;
    if (form != SIZE_MAX)
    {
        pdf_form *within = pdf_form_of(w, form);
        *(within->last_item == SIZE_MAX ? &within->first_item
                                        : &pdf_item_of(w, within->last_item)->next_of_form) = at;
        within->last_item = at;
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
        TRY(b->ink.space ? litryn_text_svg_ink_components(w, &a->ink)
                         : litryn_text_svg_pdf_numbers(w, from, 3));
        TRY(literal(w, "] /C1 ["));
        TRY(b->ink.space ? litryn_text_svg_ink_components(w, &b->ink)
                         : litryn_text_svg_pdf_numbers(w, to, 3));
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
    litryn_text_svg_gradient_geometry(g, geometry);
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
    litryn_text_svg_gradient_geometry(g, geometry);
    const double map[6] = {geometry[2], geometry[3], geometry[4],
                           geometry[5], geometry[0], geometry[1]};
    TRY(literal(w, before));
    TRY(litryn_text_svg_pdf_numbers(w, map, 6));
    return literal(w, after);
}

/* A graphic's shading dictionary, in the page's inches: axial along its angle, or radial from its
 * centre, extended past both ends; an ellipse about the unit circle, mapped where it paints. */
static litryn_result pdf_shading_dictionary(writer *w, const litryn_text_svg_graphic *g)
{
    double geometry[6];
    litryn_text_svg_gradient_geometry(g, geometry);
    TRY(literal(w, g->gradient.radial ? "<< /ShadingType 3 /ColorSpace "
                                      : "<< /ShadingType 2 /ColorSpace "));
    TRY(pdf_color_space(w, &g->gradient.stops[0].ink));
    TRY(literal(w, " /Coords ["));
    if (g->gradient.radial && !radial_round(geometry))
    {
        static const double unit[] = {0, 0, 0, 0, 0, 1};
        TRY(litryn_text_svg_pdf_numbers(w, unit, 6));
    }
    else if (g->gradient.radial)
    {
        const double coords[] = {geometry[0], geometry[1], 0,
                                 geometry[0], geometry[1], geometry[2]};
        TRY(litryn_text_svg_pdf_numbers(w, coords, 6));
    }
    else
    {
        TRY(litryn_text_svg_pdf_numbers(w, geometry, 4));
    }
    TRY(literal(w, "] /Extend [true true] /Function "));
    TRY(pdf_gradient_function(w, &g->gradient));
    return literal(w, " >> ");
}

/* A shape's shading, number `index`, as the shared resources name it. */
static litryn_result pdf_shading(writer *w, const litryn_text_svg_graphic *g, size_t index)
{
    TRY(literal(w, "/sh"));
    TRY(integer(w, index));
    TRY(literal(w, " "));
    return pdf_shading_dictionary(w, g);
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
static litryn_result pdf_stroke_form(writer *w, size_t id, const litryn_text_svg_graphic *g)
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
    TRY(pdf_object(w, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Form /FormType 1 "));
    TRY(pdf_bbox(w, w->bounds, stroke_reach(g) + FORM_ROOM, 1000));
    TRY(literal(w, "/Resources << /Pattern << /p << /PatternType 2 "));
    TRY(pdf_shading_map(w, g, "/Matrix [", "] "));
    TRY(literal(w, "/Shading "));
    TRY(pdf_shading_dictionary(w, g));
    TRY(literal(w, ">> >> >> "));
    return pdf_generated(w, id + 1, w->body.data, w->body.length);
}

/* Draws gradient stroke `index`, its form. */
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
    TRY(litryn_text_svg_ink_components(w, &fallback));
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
        {
            size_t place = 0;
            TRY(litryn_text_svg_spot_place(w->inks, ink, &place));
            return pdf_separation(w, w->inks->spots[place].name, w->inks->spots[place].fallback);
        }
        case LITRYN_INK_REGISTRATION:
            return pdf_separation(w, NULL, registration_cmyk);
        default:
            return pdf_rgb_space(w);
    }
}

/* The named colour spaces paint selects with cs (LANGUAGE §5): each spot ink the document has,
 * registration and Lab where the paint used them. */
static litryn_result pdf_color_spaces(writer *w)
{
    const size_t spots = w->inks ? w->inks->spot_count : 0;
    if (!spots && !w->file->registration && !w->file->lab && !w->pdfx)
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
        TRY(pdf_separation(w, w->inks->spots[i].name, w->inks->spots[i].fallback));
        TRY(literal(w, " "));
    }
    if (w->file->registration)
    {
        TRY(literal(w, "/all "));
        TRY(pdf_separation(w, NULL, registration_cmyk));
        TRY(literal(w, " "));
    }
    if (w->file->lab)
    {
        TRY(literal(w, "/lab "));
        TRY(pdf_color_space(w, &(const litryn_ink){.space = LITRYN_INK_LAB}));
        TRY(literal(w, " "));
    }
    return literal(w, ">> ");
}

static litryn_result pdf_graphic(writer *w, const litryn_text_svg_graphic *g, size_t index)
{
    if (g->op != LITRYN_TEXT_SVG_PAINT)
    {
        return pdf_operation(w, g, index);
    }
    /* A figure is content; every other shape or image, and whatever defines a mask, decoration. */
    const bool shows = (g->figure || g->page_picture) && !w->mask_depth &&
                       !pdf_scope_hidden(w, w->scope_parent[index]);
    size_t figure_tag = SIZE_MAX;
    if (g->figure && shows && w->structure && g->figure_elsewhere)
    {
        figure_tag = g->figure_tag;
        if (figure_tag != SIZE_MAX && figure_tag >= w->file->document_tags)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    else if (g->figure && shows && w->structure && w->structure->line_tags &&
             g->figure_line != SIZE_MAX)
    {
        figure_tag = w->structure->line_tags[g->figure_line];
    }
    if (g->page_picture && shows)
    {
        const litryn_text_svg_structure *q = w->structure;
        if (!q || g->page_picture > q->page_pictures)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The pages' pictures are the file's last (pdf_tags_read). */
        figure_tag = w->file->tags.length - q->page_pictures + (g->page_picture - 1);
        const litryn_text_svg_tag *tag = pdf_element(w, figure_tag);
        if (!tag->page_box || tag->line != w->current_page ||
            tag->role != LITRYN_TEXT_SVG_ROLE_FIGURE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (figure_tag != SIZE_MAX && g->in_text && !g->figure_elsewhere)
    {
        /* An object in its line with alternative text: its own Figure, as its U+FFFC is. */
        const size_t span = pdf_span_at(w, w->order[g->figure_line].display, g->in_text_logical);
        const size_t tag = span != SIZE_MAX ? w->structure->spans[span].tag : SIZE_MAX;
        if (tag != SIZE_MAX && w->structure->tags[tag].role == LITRYN_TEXT_SVG_ROLE_FIGURE &&
            w->structure->spans[span].logical_start == g->in_text_logical)
        {
            figure_tag = tag;
        }
    }
    if (figure_tag != SIZE_MAX)
    {
        TRY(pdf_mark_content(w, figure_tag, pdf_element(w, figure_tag)->key));
    }
    else
    {
        TRY(literal(w, "/Artifact BMC\n"));
    }
    w->file->overprints = w->file->overprints || g->overprint;
    TRY(literal(w, g->overprint ? "q\n/ov gs\n" : "q\n"));
    const litryn_u32 rgb = (litryn_u32)(g->rgb[0] << 16 | g->rgb[1] << 8 | g->rgb[2]);
    const litryn_path_segment *path = g->path ? g->path : g->outline_count ? g->outline : NULL;
    if (path)
    {
        if (!g->gradient.count)
        {
            TRY(litryn_text_svg_pdf_color(w, rgb, &g->ink, g->outlined));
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
            TRY(pdf_stroke_do(w, w->graphic_names[index]));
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
            TRY(g->gradient.count ? pdf_shade(w, g, w->graphic_names[index], g->even_odd)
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
        TRY(litryn_text_svg_pdf_numbers(w, clip, 4));
        TRY(literal(w, "re W n\n"));
        /* PDF image sample rows start at the top of the unit square. Native
         * page coordinates point down; this negative local scale preserves it. A placed page's
         * form is its box as shown, in points from its lower left, scaled to the image. */
        double across = 1;
        double down = 1;
        if (im->format == LITRYN_TEXT_SVG_PDF)
        {
            const pdf_image *placed =
                &((const pdf_image *)w->file->images.data)[w->graphic_names[index]];
            across = (double)placed->size[0] / (double)LITRYN_PDF_UNIT;
            down = (double)placed->size[1] / (double)LITRYN_PDF_UNIT;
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
        TRY(litryn_text_svg_pdf_numbers(w, matrix, 6));
        /* A placed page's content assumes a page's first state, not this one's: black in
         * DeviceGray, lines 1 unit wide, butt, mitred at 10, solid. */
        TRY(literal(w, im->format == LITRYN_TEXT_SVG_PDF ? "cm 0 g 0 G 1 w 0 J 0 j 10 M [] 0 d /im"
                                                         : "cm /im"));
        TRY(integer(w, w->graphic_names[index]));
        TRY(literal(w, " Do\n"));
    }
    else
    {
        if (gradient_stroke(g))
        {
            ++w->work.graphics;
            TRY(pdf_stroke_do(w, w->graphic_names[index]));
            return literal(w, "Q\nEMC\n");
        }
        if (g->line || !g->gradient.count)
        {
            TRY(litryn_text_svg_pdf_color(w, rgb, &g->ink, g->line));
        }
        const double start[] = {(double)g->left / 4294967296.0, (double)g->top / 4294967296.0};
        TRY(litryn_text_svg_pdf_numbers(w, start, 2));
        if (g->line)
        {
            TRY(literal(w, "m "));
            const double end[] = {(double)g->right / 4294967296.0,
                                  (double)g->bottom / 4294967296.0};
            TRY(litryn_text_svg_pdf_numbers(w, end, 2));
            TRY(literal(w, "l "));
            TRY(pdf_stroke(w, g, false));
        }
        else
        {
            const double extent[] = {(double)(g->right - g->left) / 4294967296.0,
                                     (double)(g->bottom - g->top) / 4294967296.0};
            TRY(litryn_text_svg_pdf_numbers(w, extent, 2));
            TRY(literal(w, g->gradient.count ? "re " : "re f\n"));
            if (g->gradient.count)
            {
                TRY(pdf_shade(w, g, w->graphic_names[index], g->even_odd));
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
            w->page_masks[w->page_mask_count++] = w->next_form;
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

/* The most masks any page holds: the size of a table of a page's masks. */
size_t litryn_text_svg_page_masks(const litryn_text_svg_graphic *graphics, size_t count)
{
    size_t most = 0;
    size_t held = 0;
    size_t page = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        held = graphics[i].page == page ? held : 0;
        page = graphics[i].page;
        held += graphics[i].op == LITRYN_TEXT_SVG_MASK_OPEN;
        most = held > most ? held : most;
    }
    return most;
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
        TRY(litryn_text_svg_append(w, &digit, 1));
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

bool litryn_text_svg_pdf_cluster_key(const writer *w, size_t cluster,
                                     const litryn_text_display_cluster *c, pdf_key *key)
{
    if (!w->text_codes || w->text_codes[cluster] == UINT32_MAX)
    {
        return false;
    }
    /* A repeated line is generated: no link is made of it, and its maths, read the same, is in
     * no element. */
    const litryn_text_svg_line *line = &w->order[c->geometry.line];
    const size_t display = line->repeated ? SIZE_MAX : line->display;
    key->link = pdf_link_at(w, display, c->logical_start);
    key->formula = pdf_formula_at(w, line->display, c->logical_start);
    key->span = pdf_span_at(w, display, c->logical_start);
    return true;
}

bool litryn_text_svg_pdf_key_same(const pdf_key *a, const pdf_key *b)
{
    return a->link == b->link && a->formula == b->formula && a->span == b->span;
}

/* Open the sequence `key` names for `line`, recording its content item (SIZE_MAX: none). */
static litryn_result pdf_sequence_open(writer *w, size_t line, const pdf_key *key, size_t logical,
                                       size_t *item)
{
    const litryn_text_svg_structure *q = w->structure;
    const size_t line_tag = q->line_tags ? q->line_tags[line] : SIZE_MAX;
    const bool repeated = w->order[line].repeated;
    const litryn_text_svg_formula *f = key->formula != SIZE_MAX ? &q->formulas[key->formula] : NULL;
    const size_t tag = f && !repeated && f->tag != SIZE_MAX ? f->tag
                       : key->span != SIZE_MAX              ? q->spans[key->span].tag
                       : key->link != SIZE_MAX && q->links[key->link].tag != SIZE_MAX
                           ? q->links[key->link].tag
                           : line_tag;
    if (tag == SIZE_MAX)
    {
        *item = SIZE_MAX;
        TRY(literal(w, "/Artifact << /Type /Pagination >> BDC\n"));
    }
    else
    {
        *item = w->file->items.length;
        TRY(pdf_mark_content(w, tag, logical));
    }
    return LITRYN_OK;
}

/* A text string as a marked-content property: UTF-16BE with its mark, in hex. */
litryn_result litryn_text_svg_pdf_text_string(writer *w, const unsigned char *text, size_t length)
{
    return pdf_text_string(w, text, length);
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
    const litryn_page_box *box = &v->page_boxes[litryn_text_display_line_page(v, line)];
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

static const char *pdf_text_at(const writer *w, size_t text, size_t *length)
{
    const pdf_text *t = &((const pdf_text *)w->file->texts.data)[text];
    *length = t->length;
    return (const char *)w->file->text_bytes.data + t->at;
}

const unsigned char *litryn_text_svg_pdf_text(const writer *w, size_t text, size_t *length)
{
    return (const unsigned char *)pdf_text_at(w, text, length);
}

static bool pdf_text_same(const writer *w, size_t index, const void *key)
{
    const pdf_cluster_text *k = key;
    size_t length = 0;
    const char *text = pdf_text_at(w, index, &length);
    return length == k->length && !memcmp(text, k->text, length);
}

/* The number of a text, kept once however many clusters read as it. */
static litryn_result pdf_text_find(writer *w, const pdf_cluster_text *text, litryn_u32 *code)
{
    litryn_u64 hash = UINT64_C(14695981039346656037);
    for (size_t k = 0; k < text->length; ++k)
    {
        hash = (hash ^ text->text[k]) * UINT64_C(1099511628211);
    }
    pdf_file *f = w->file;
    size_t at = 0;
    TRY(litryn_text_svg_pdf_find(w, &f->text_table, hash, pdf_text_same, text, &at));
    if (at == f->texts.length)
    {
        const pdf_text kept = {f->text_bytes.length, text->length};
        TRY(litryn_text_svg_pdf_room(w, &f->text_bytes, text->length));
        TRY(litryn_vector_append(&f->text_bytes, text->text, text->length));
        TRY(litryn_text_svg_pdf_push(w, &f->texts, &kept));
    }
    *code = (litryn_u32)at;
    return LITRYN_OK;
}

/* What every displayed cluster of the pages reads as. */
static litryn_result pdf_text_index(writer *w, const litryn_text_display_view *v)
{
    if (v->cluster_count >= UINT32_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    TRY(pdf_plan_array(w, 4, v->cluster_count, sizeof(litryn_u32), _Alignof(litryn_u32),
                       (void **)&w->text_codes));
    TRY(pdf_plan_array(w, 5, v->cluster_count, sizeof(pdf_cluster_text), _Alignof(pdf_cluster_text),
                       (void **)&w->cluster_texts));
    /* Each cluster's text as it stands, told apart below. */
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, 0);
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_text_display_cluster c = litryn_text_display_read_cluster(&records, i);
        w->text_codes[i] = (litryn_u32)i;
        w->cluster_texts[i] = (pdf_cluster_text){NULL, 0};
        if (!c.text_length || !v->display_length || c.geometry.suppressed ||
            c.geometry.display_empty || c.geometry.first_glyph >= v->draw_count ||
            c.text_start > v->display_length || c.text_length > v->display_length - c.text_start)
        {
            continue;
        }
        /* A cluster with no logical bytes is the hyphen a line break inserted. It reads as U+00AD,
         * PDF's incidental hyphen, so the word it divides is still one word (ISO 32000 14.8.2.2).
         */
        static const unsigned char incidental[] = {0xc2, 0xad};
        const bool inserted = !c.logical_length;
        size_t held = 0;
        const unsigned char *text = litryn_text_display_text(v, c.text_start, &held);
        w->cluster_texts[i] = (pdf_cluster_text){inserted ? incidental : text,
                                                 inserted ? sizeof(incidental) : c.text_length};
        /* A mark or a format character (a soft hyphen, a joiner) set with no width of its own
         * has no box a reader could find a word's letters in: it reads with the cluster on its
         * line whose text it continues, which reads as both. */
        if (c.geometry.inline_start != c.geometry.inline_end || inserted)
        {
            continue;
        }
        litryn_u32 first = 0;
        (void)litryn_text_svg_utf8_scalar(text, c.text_length, &first);
        const hb_unicode_general_category_t category =
            hb_unicode_general_category(hb_unicode_funcs_get_default(), first);
        if (category != HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK &&
            category != HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK &&
            category != HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK &&
            category != HB_UNICODE_GENERAL_CATEGORY_FORMAT)
        {
            continue;
        }
        for (size_t n = 0; n < 2; ++n)
        {
            const size_t j = n ? i + 1 : i - 1;
            if ((!n && !i) || (n && j >= v->cluster_count))
            {
                continue;
            }
            const litryn_text_display_cluster other = litryn_text_display_read_cluster(&records, j);
            if (other.geometry.page == c.geometry.page && other.geometry.line == c.geometry.line &&
                other.logical_length && other.text_length && !other.geometry.suppressed &&
                !other.geometry.display_empty && other.text_start <= v->display_length &&
                other.text_length <= v->display_length - other.text_start &&
                other.text_start + other.text_length == c.text_start)
            {
                w->text_codes[i] = (litryn_u32)j;
                break;
            }
        }
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        size_t root = i;
        for (size_t step = 0; w->text_codes[root] != root && step < v->cluster_count; ++step)
        {
            root = w->text_codes[root];
        }
        if (root != i && w->text_codes[root] == root && w->cluster_texts[root].text)
        {
            pdf_cluster_text *e = &w->cluster_texts[root];
            const unsigned char *end = w->cluster_texts[i].text + w->cluster_texts[i].length;
            e->length = end > e->text + e->length ? (size_t)(end - e->text) : e->length;
        }
    }
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const bool reads = w->text_codes[i] == i && w->cluster_texts[i].text;
        w->text_codes[i] = UINT32_MAX;
        TRY(reads ? pdf_text_find(w, &w->cluster_texts[i], &w->text_codes[i]) : LITRYN_OK);
    }
    return LITRYN_OK;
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
    TRY(pdf_plan_array(w, 6, w->graphic_count, sizeof(size_t), _Alignof(size_t),
                       (void **)&w->graphic_names));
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
               (l == v->line_count ||
                w->graphics[next].page < litryn_text_display_line_page(v, l) ||
                (w->graphics[next].page == litryn_text_display_line_page(v, l) &&
                 w->graphics[next].before_line <= l)))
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
            else if (g->op == LITRYN_TEXT_SVG_PAINT && (g->figure || g->page_picture))
            {
                w->scope_parent[next] = depth ? stack[depth - 1] : SIZE_MAX;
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
        w->page_cursor[p] = litryn_text_display_page_at(v, p).first_line;
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const size_t line = structure->logical[i];
        if (line >= v->line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const size_t page = litryn_text_display_line_page(v, line);
        if (w->page_cursor[page] == litryn_text_display_page_at(v, page).first_line +
                                        litryn_text_display_page_at(v, page).line_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Not a permutation of the lines. */
        }
        w->page_lines[w->page_cursor[page]++] = line;
    }
    return LITRYN_OK;
}

/* A new link on the page being written: what of `line` it covers so far, its object, and its place
 * in the parent tree when an element holds it. */
static litryn_result pdf_link_begin(writer *w, litryn_vector *fragments, const pdf_fragment *f)
{
    pdf_file *file = w->file;
    pdf_link link = {.page = w->current_page,
                     .tag = w->structure->links[f->link].tag,
                     .key = file->page_count + file->parents.length,
                     .next = SIZE_MAX};
    TRY(w->pdfx ? LITRYN_OK : pdf_take(w, 1, &link.object));
    const size_t at = file->links.length;
    if (link.tag != SIZE_MAX)
    {
        pdf_tag *tag = pdf_tag_of(w, link.tag);
        *(tag->last_link == SIZE_MAX ? &tag->first_link
                                     : &((pdf_link *)file->links.data)[tag->last_link].next) = at;
        tag->last_link = at;
        const pdf_parent parent = {at, true};
        TRY(w->pdfx ? LITRYN_OK : litryn_text_svg_pdf_push(w, &file->parents, &parent));
    }
    TRY(litryn_text_svg_pdf_push(w, &file->links, &link));
    return litryn_text_svg_pdf_push(w, fragments, f);
}

/* Each link's extent on each line of page p, from the clusters native layout placed: one annotation
 * per visually contiguous run, so a wrapped link has one for each line and bidi may divide it
 * further. */
static litryn_result pdf_page_links(writer *w, const litryn_text_display_view *v, size_t p,
                                    litryn_vector *fragments)
{
    if (!w->structure || !w->structure->link_count)
    {
        return LITRYN_OK;
    }
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
    const litryn_glyph_geometry_page page = litryn_text_display_page_at(v, p);
    for (size_t i = page.first_line; i < page.first_line + page.line_count; ++i)
    {
        const size_t line = w->page_lines[i];
        if (w->order[line].repeated || pdf_scope_hidden(w, w->line_scope[line]))
        {
            continue;
        }
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
        size_t current = SIZE_MAX;
        for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
        {
            if (w->text_codes[c] == UINT32_MAX)
            {
                continue;
            }
            const litryn_text_display_cluster cluster =
                litryn_text_display_read_cluster(&records, c);
            const size_t link = pdf_link_at(w, w->order[line].display, cluster.logical_start);
            const litryn_layout_unit a = cluster.geometry.inline_start;
            const litryn_layout_unit b = cluster.geometry.inline_end;
            const litryn_layout_unit left = a < b ? a : b;
            const litryn_layout_unit right = a < b ? b : a;
            if (link != current && link != SIZE_MAX)
            {
                pdf_fragment f = {.link = link, .line = line, .left = left, .right = right};
                f.turned = l.turned && litryn_text_display_cluster_turn(
                                           litryn_text_display_records_at(v, p), &cluster, &f.turn);
                TRY(pdf_link_begin(w, fragments, &f));
            }
            else if (link != SIZE_MAX)
            {
                pdf_fragment *f = &((pdf_fragment *)fragments->data)[fragments->length - 1];
                f->left = left < f->left ? left : f->left;
                f->right = right > f->right ? right : f->right;
            }
            current = link;
        }
    }
    return LITRYN_OK;
}

static const pdf_tag unplaced_tag = {.first_item = SIZE_MAX,
                                     .last_item = SIZE_MAX,
                                     .first_link = SIZE_MAX,
                                     .last_link = SIZE_MAX,
                                     .first_child = SIZE_MAX,
                                     .last_child = SIZE_MAX,
                                     .next_child = SIZE_MAX,
                                     .page = SIZE_MAX,
                                     .start = SIZE_MAX};

/* A figure's box in its page's user space, page `p` of those being written. */
static void pdf_tag_box(const writer *w, const litryn_text_display_view *v, size_t p,
                        const litryn_text_svg_tag *tag, double box[4])
{
    for (size_t k = 0; k < 4; ++k)
    {
        const double x = (double)tag->box[k & 1u ? 2 : 0] / 4294967296.0;
        const double y = (double)tag->box[k & 2u ? 3 : 1] / 4294967296.0;
        double at[2] = {x * 72, ((double)v->page_boxes[p].paper_height / 4294967296.0 - y) * 72};
        if (!tag->page_box) /* The page tree's picture already carries its world transform. */
        {
            pdf_user_point(w, v, tag->line, x, y, at);
        }
        box[0] = !k || at[0] < box[0] ? at[0] : box[0];
        box[1] = !k || at[1] < box[1] ? at[1] : box[1];
        box[2] = !k || at[0] > box[2] ? at[0] : box[2];
        box[3] = !k || at[1] > box[3] ? at[1] : box[3];
    }
}

/* What the pages say of the structure tree, the bookmarks and the destinations: their pictures, the
 * figures' boxes, where each titled heading is first read, and the places links go to. */
static litryn_result pdf_tags_read(writer *w, const litryn_text_display_view *v)
{
    pdf_file *f = w->file;
    const litryn_text_svg_structure *q = w->structure;
    if (!q)
    {
        return f->pages_written && f->document_tags ? LITRYN_ERROR_INVALID_ARGUMENT : LITRYN_OK;
    }
    if (q->page_pictures > q->tag_count ||
        (f->pages_written && q->tag_count - q->page_pictures != f->document_tags))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t tags = q->tag_count - q->page_pictures;
    const size_t fresh = (f->pages_written ? 0 : tags) + q->page_pictures;
    f->document_tags = tags;
    TRY(litryn_text_svg_pdf_room(w, &f->tags, fresh));
    for (size_t i = 0; i < fresh; ++i)
    {
        TRY(litryn_vector_append(&f->tags, &unplaced_tag, 1));
    }
    for (size_t t = 0; t < q->tag_count; ++t)
    {
        const litryn_text_svg_tag *tag = &q->tags[t];
        const bool picture = t >= tags;
        /* Where it is boxed is one of these pages, or one of their lines. */
        const bool here =
            tag->page_box ? tag->line >= w->first_page && tag->line - w->first_page < v->page_count
                          : tag->line < v->line_count;
        if ((unsigned)tag->role >= LITRYN_TEXT_SVG_ROLE_COUNT ||
            (picture && (!tag->page_box || !here)))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (picture)
        {
            TRY(litryn_text_svg_pdf_push(w, &f->pictures, tag));
        }
        if (tag->boxed && here)
        {
            pdf_tag *kept = pdf_tag_of(w, picture ? f->tags.length - q->tag_count + t : t);
            pdf_tag_box(w, v, tag->page_box ? tag->line - w->first_page : 0, tag, kept->box);
            kept->boxed = true;
        }
    }
    for (size_t line = 0; q->line_tags && line < v->line_count; ++line)
    {
        const size_t t = q->line_tags[line];
        if (t == SIZE_MAX || q->tags[t].role != LITRYN_TEXT_SVG_ROLE_H ||
            !q->tags[t].title_length || w->order[line].omitted || w->order[line].repeated ||
            pdf_scope_hidden(w, w->line_scope[line]))
        {
            continue;
        }
        const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
        pdf_tag *tag = pdf_tag_of(w, t);
        if (tag->page == SIZE_MAX || l.logical_start < tag->start)
        {
            tag->page = w->first_page + l.page;
            tag->start = l.logical_start;
            pdf_user_point(w, v, line, (double)l.inline_origin / 4294967296.0,
                           (double)l.block_start / 4294967296.0, tag->at);
        }
    }
    for (size_t i = 0; i < q->destination_count; ++i)
    {
        const litryn_text_svg_destination *d = &q->destinations[i];
        pdf_destination kept = {.name = d->name, .page = d->page, .fit = d->fit};
        if (d->line != SIZE_MAX)
        {
            if (d->line >= v->line_count)
            {
                continue;
            }
            const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, d->line);
            pdf_user_point(w, v, d->line, (double)l.inline_origin / 4294967296.0,
                           (double)l.block_start / 4294967296.0, kept.at);
            kept.page = w->first_page + l.page;
            kept.fit = false;
        }
        else if (d->page >= w->first_page && d->page - w->first_page < v->page_count)
        {
            /* A page, whole, or a frame's top left on it (LANGUAGE §12). */
            kept.at[0] = (double)d->left / 4294967296.0 * 72;
            kept.at[1] =
                ((double)v->page_boxes[d->page - w->first_page].paper_height - (double)d->top) /
                4294967296.0 * 72;
        }
        else
        {
            continue;
        }
        TRY(litryn_text_svg_pdf_push(w, &f->destinations, &kept));
    }
    return LITRYN_OK;
}

/* What only the pages just written needed. */
static void pdf_pages_release(writer *w)
{
#define RELEASE(field, slot, T) \
    litryn_text_svg_pdf_array_release(w, w->field, w->plan_sizes[slot], 1, _Alignof(T)); \
    w->field = NULL; \
    w->plan_sizes[slot] = 0;
    RELEASE(line_scope, 0, size_t)
    RELEASE(scope_parent, 1, size_t)
    RELEASE(page_lines, 2, size_t)
    RELEASE(page_cursor, 3, size_t)
    RELEASE(text_codes, 4, litryn_u32)
    RELEASE(cluster_texts, 5, pdf_cluster_text)
    RELEASE(graphic_names, 6, size_t)
#undef RELEASE
    litryn_text_svg_pdf_fonts_read_release(w);
    litryn_text_svg_pdf_order_release(w);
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
    TRY(litryn_text_svg_append(w, (const char *)language, length));
    return literal(w, ")");
}

static litryn_result pdf_mcr(writer *w, const pdf_item *item)
{
    TRY(literal(w, "<< /Type /MCR /Pg "));
    TRY(pdf_reference(w, pdf_page_object(item->page)));
    if (item->form != SIZE_MAX)
    {
        TRY(literal(w, "/Stm "));
        TRY(pdf_reference(w, pdf_form_of(w, item->form)->object));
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

/* Each element's elements, in logical order, and whether anything of it is placed: an element with
 * nothing placed under it, overset or never composed, has no place in the tree. */
static litryn_result pdf_tags_join(writer *w)
{
    const size_t tags = w->file->tags.length;
    for (size_t t = 0; t < tags; ++t)
    {
        const size_t parent = pdf_element(w, t)->parent;
        if (parent == SIZE_MAX)
        {
            continue;
        }
        if (parent >= t)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        pdf_tag *above = pdf_tag_of(w, parent);
        *(above->last_child == SIZE_MAX ? &above->first_child
                                        : &pdf_tag_of(w, above->last_child)->next_child) = t;
        above->last_child = t;
    }
    for (size_t t = tags; t-- > 0;)
    {
        pdf_tag *tag = pdf_tag_of(w, t);
        const size_t parent = pdf_element(w, t)->parent;
        tag->used = tag->used || tag->first_item != SIZE_MAX;
        if (tag->used && parent != SIZE_MAX)
        {
            pdf_tag_of(w, parent)->used = true;
        }
    }
    /* Every cell of a row that is read, an empty one too, so the cells keep their columns. */
    for (size_t t = 0; t < tags; ++t)
    {
        const litryn_text_svg_tag *tag = pdf_element(w, t);
        if ((tag->role == LITRYN_TEXT_SVG_ROLE_TH || tag->role == LITRYN_TEXT_SVG_ROLE_TD) &&
            tag->parent != SIZE_MAX && pdf_tag_of(w, tag->parent)->used)
        {
            pdf_tag_of(w, t)->used = true;
        }
    }
    return LITRYN_OK;
}

/* The parent tree: each page's marked content's elements in order, then each form's and each
 * annotation's as they came. */
static litryn_result pdf_parent_tree(writer *w, size_t tag_base)
{
    const pdf_file *f = w->file;
    TRY(literal(w, "<< /Nums [ "));
    for (size_t p = 0; p < f->page_count; ++p)
    {
        const size_t *first = (const size_t *)f->page_items.data + p;
        const size_t end = p + 1 < f->page_count ? first[1] : f->items.length;
        TRY(integer(w, p));
        TRY(literal(w, " [ "));
        for (size_t i = first[0]; i < end; ++i)
        {
            if (pdf_item_of(w, i)->form == SIZE_MAX)
            {
                TRY(pdf_reference(w, tag_base + pdf_item_of(w, i)->tag));
            }
        }
        TRY(literal(w, "] "));
    }
    for (size_t k = 0; k < f->parents.length; ++k)
    {
        const pdf_parent *parent = (const pdf_parent *)f->parents.data + k;
        TRY(integer(w, f->page_count + k));
        TRY(literal(w, " "));
        if (parent->link)
        {
            TRY(pdf_reference(w, tag_base + ((pdf_link *)f->links.data)[parent->index].tag));
            continue;
        }
        TRY(literal(w, "[ "));
        for (size_t i = pdf_form_of(w, parent->index)->first_item; i != SIZE_MAX;
             i = pdf_item_of(w, i)->next_of_form)
        {
            TRY(pdf_reference(w, tag_base + pdf_item_of(w, i)->tag));
        }
        TRY(literal(w, "] "));
    }
    return literal(w, "] >>\nendobj\n");
}

/* The structure tree, in logical order, after everything it points to has its number. The tree
 * reads the document; pages and paint are only what its leaves point into. */
static litryn_result pdf_structure_write(writer *w, const pdf_ends *ends, pdf_kid *held)
{
    const pdf_file *f = w->file;
    const size_t tags = f->tags.length;
    const size_t document = ends->structure + 2;
    const size_t tag_base = ends->structure + 3;
    TRY(pdf_object(w, ends->structure));
    TRY(literal(w, "<< /Type /StructTreeRoot /K "));
    TRY(pdf_reference(w, document));
    TRY(literal(w, "/ParentTree "));
    TRY(pdf_reference(w, ends->structure + 1));
    TRY(literal(w, "/ParentTreeNextKey "));
    TRY(integer(w, f->page_count + f->parents.length));
    TRY(literal(w, " >>\nendobj\n"));
    TRY(pdf_object(w, ends->structure + 1));
    TRY(pdf_parent_tree(w, tag_base));
    TRY(pdf_object(w, document));
    TRY(literal(w, "<< /Type /StructElem /S /Document /P "));
    TRY(pdf_reference(w, ends->structure));
    TRY(literal(w, "/K [ "));
    for (size_t t = 0; t < tags; ++t)
    {
        if (pdf_element(w, t)->parent == SIZE_MAX && pdf_tag_of(w, t)->used)
        {
            TRY(pdf_reference(w, tag_base + t));
        }
    }
    TRY(literal(w, "] >>\nendobj\n"));
    size_t files = 0; /* Formulas with MathML before this element. */
    for (size_t t = 0; t < tags; ++t)
    {
        const litryn_text_svg_tag *tag = pdf_element(w, t);
        const pdf_tag *placed = pdf_tag_of(w, t);
        /* An associated file is PDF 2.0's: PDF/X-4, on PDF 1.6, writes none. */
        const bool file =
            tag->role == LITRYN_TEXT_SVG_ROLE_FORMULA && tag->mathml_length && !w->pdfx;
        files += file;
        TRY(pdf_object(w, tag_base + t));
        if (!placed->used)
        {
            TRY(literal(w, "null\nendobj\n"));
            continue;
        }
        size_t kids = 0;
        for (size_t i = placed->first_item; i != SIZE_MAX; i = pdf_item_of(w, i)->next_of_tag)
        {
            held[kids++] = (pdf_kid){pdf_item_of(w, i)->key, i, 0};
        }
        for (size_t c = placed->first_child; c != SIZE_MAX; c = pdf_tag_of(w, c)->next_child)
        {
            if (pdf_tag_of(w, c)->used)
            {
                /* Blocks read in array order, after any content of their own; a figure's
                 * caption before or after its picture, as written. */
                const litryn_text_svg_role role = pdf_element(w, c)->role;
                const size_t key =
                    role == LITRYN_TEXT_SVG_ROLE_LINK || role == LITRYN_TEXT_SVG_ROLE_FORMULA ||
                            role == LITRYN_TEXT_SVG_ROLE_SPAN ||
                            role == LITRYN_TEXT_SVG_ROLE_NOTE ||
                            (role == LITRYN_TEXT_SVG_ROLE_FIGURE && pdf_text_role(tag->role)) ||
                            (role == LITRYN_TEXT_SVG_ROLE_CAPTION &&
                             tag->role == LITRYN_TEXT_SVG_ROLE_FIGURE)
                        ? pdf_element(w, c)->key
                        : SIZE_MAX / 2 + c;
                held[kids++] = (pdf_kid){key, c, 1};
            }
        }
        size_t ordinal = 0;
        for (size_t i = placed->first_link; i != SIZE_MAX; i = ((pdf_link *)f->links.data)[i].next)
        {
            held[kids++] = (pdf_kid){SIZE_MAX / 4 * 3 + ordinal++, i, 2};
        }
        pdf_order_kids(held, kids);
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
            TRY(pdf_reference(w, ends->mathml + 2 * (files - 1)));
            TRY(literal(w, "] "));
        }
        if (placed->boxed)
        {
            TRY(literal(w, "/A << /O /Layout /BBox ["));
            TRY(litryn_text_svg_pdf_numbers(w, placed->box, 4));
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
        /* The page of its first content in a page's own stream is the element's /Pg, and each
         * content there is its bare MCID (ISO 32000-1 14.7.4.2); content on another page or in a
         * form is a marked-content reference naming its own. */
        size_t page = SIZE_MAX;
        for (size_t k = 0; k < kids && page == SIZE_MAX; ++k)
        {
            const pdf_item *item = held[k].kind == 0 ? pdf_item_of(w, held[k].index) : NULL;
            page = item && item->form == SIZE_MAX ? item->page : SIZE_MAX;
        }
        if (page != SIZE_MAX)
        {
            TRY(literal(w, "/Pg "));
            TRY(pdf_reference(w, pdf_page_object(page)));
        }
        TRY(literal(w, "/K [ "));
        for (size_t k = 0; k < kids; ++k)
        {
            const pdf_kid *kid = &held[k];
            const pdf_item *item = kid->kind == 0 ? pdf_item_of(w, kid->index) : NULL;
            if (item && item->form == SIZE_MAX && item->page == page)
            {
                TRY(integer(w, item->mcid));
                TRY(literal(w, " "));
            }
            else if (item)
            {
                TRY(pdf_mcr(w, item));
            }
            else if (kid->kind == 1)
            {
                TRY(pdf_reference(w, tag_base + kid->index));
            }
            else if (!w->pdfx) /* PDF/X-4 writes no link annotation. */
            {
                const pdf_link *link = (const pdf_link *)f->links.data + kid->index;
                TRY(literal(w, "<< /Type /OBJR /Pg "));
                TRY(pdf_reference(w, pdf_page_object(link->page)));
                TRY(literal(w, "/Obj "));
                TRY(pdf_reference(w, link->object));
                TRY(literal(w, ">> "));
            }
        }
        TRY(literal(w, "] >>\nendobj\n"));
    }
    return LITRYN_OK;
}

static litryn_result pdf_structure_objects(writer *w, const pdf_ends *ends)
{
    const pdf_file *f = w->file;
    TRY(pdf_tags_join(w));
    /* An element's kids are at most every element, content item and annotation. */
    if (f->tags.length > SIZE_MAX - f->items.length - f->links.length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t most = f->tags.length + f->items.length + f->links.length;
    pdf_kid *kids = NULL;
    TRY(litryn_text_svg_pdf_array(w, most, sizeof(pdf_kid), _Alignof(pdf_kid), (void **)&kids));
    const litryn_result r = pdf_structure_write(w, ends, kids);
    litryn_text_svg_pdf_array_release(w, kids, most, sizeof(pdf_kid), _Alignof(pdf_kid));
    return r;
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
            TRY(litryn_text_svg_append(w, (const char *)at, 1));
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

static int pdf_destination_order(const void *a, const void *b)
{
    return strcmp(((const pdf_destination *)a)->name, ((const pdf_destination *)b)->name);
}

/* A place on a page: where a link's or a bookmark's view starts. */
static litryn_result pdf_place_write(writer *w, size_t page, const double at[2], bool fit)
{
    TRY(literal(w, "["));
    TRY(pdf_reference(w, pdf_page_object(page)));
    if (fit)
    {
        return literal(w, " /Fit] ");
    }
    TRY(literal(w, " /XYZ "));
    TRY(litryn_text_svg_pdf_numbers(w, at, 2));
    return literal(w, "null] ");
}

/* Every place links go to, in the order of their names. */
static litryn_result pdf_destination_objects(writer *w, const pdf_ends *ends)
{
    litryn_vector *list = &w->file->destinations;
    if (list->length)
    {
        qsort(list->data, list->length, sizeof(pdf_destination), pdf_destination_order);
    }
    TRY(pdf_object(w, ends->destinations));
    TRY(literal(w, "<< "));
    for (size_t i = 0; i < list->length; ++i)
    {
        const pdf_destination *d = (const pdf_destination *)list->data + i;
        TRY(pdf_name(w, d->name));
        TRY(literal(w, " "));
        TRY(pdf_place_write(w, d->page, d->at, d->fit));
    }
    return literal(w, ">>\nendobj\n");
}

/* PDF bookmarks (LANGUAGE §7): each titled heading that is read, in reading order, at the start of
 * the first line it is read on, titled with its plain text. A heading nests under the nearest one
 * before it of a lower level, whatever levels lie between; every item is open. */
static bool pdf_marked(const writer *w, size_t tag)
{
    const litryn_text_svg_tag *t = pdf_element(w, tag);
    return t->role == LITRYN_TEXT_SVG_ROLE_H && t->title_length &&
           pdf_tag_of(w, tag)->page != SIZE_MAX;
}

static size_t pdf_mark_count(const writer *w)
{
    size_t count = 0;
    for (size_t t = 0; t < w->file->tags.length; ++t)
    {
        count += pdf_marked(w, t);
    }
    return count;
}

/* The bookmarks' tree; the first and the last that stand in none. */
static litryn_result pdf_marks_join(const writer *w, pdf_mark *marks, size_t ends[2])
{
    size_t stack[8];
    size_t depth = 0;
    size_t count = 0;
    ends[0] = ends[1] = SIZE_MAX;
    for (size_t t = 0; t < w->file->tags.length; ++t)
    {
        if (!pdf_marked(w, t))
        {
            continue;
        }
        const size_t k = count++;
        marks[k] = (pdf_mark){t, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 0};
        pdf_mark *m = &marks[k];
        const unsigned level = pdf_element(w, t)->level;
        while (depth && pdf_element(w, marks[stack[depth - 1]].tag)->level >= level)
        {
            --depth;
        }
        m->parent = depth ? stack[depth - 1] : SIZE_MAX;
        size_t *before = m->parent == SIZE_MAX ? &ends[1] : &marks[m->parent].last;
        if (*before == SIZE_MAX)
        {
            *(m->parent == SIZE_MAX ? &ends[0] : &marks[m->parent].first) = k;
        }
        else
        {
            marks[*before].next = k;
            m->previous = *before;
        }
        *before = k;
        for (size_t up = m->parent; up != SIZE_MAX; up = marks[up].parent)
        {
            ++marks[up].descendants;
        }
        if (depth == sizeof(stack) / sizeof(stack[0]))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT; /* Levels are 1 to 6. */
        }
        stack[depth++] = k;
    }
    return LITRYN_OK;
}

static litryn_result pdf_outline_write(writer *w, size_t object, pdf_mark *marks, size_t count)
{
    size_t outer[2];
    TRY(pdf_marks_join(w, marks, outer));
    TRY(pdf_object(w, object));
    TRY(literal(w, "<< /Type /Outlines /First "));
    TRY(pdf_reference(w, object + 1 + outer[0]));
    TRY(literal(w, "/Last "));
    TRY(pdf_reference(w, object + 1 + outer[1]));
    TRY(literal(w, "/Count "));
    TRY(integer(w, count));
    TRY(literal(w, " >>\nendobj\n"));
    for (size_t k = 0; k < count; ++k)
    {
        const pdf_mark *m = &marks[k];
        const litryn_text_svg_tag *tag = pdf_element(w, m->tag);
        TRY(pdf_object(w, object + 1 + k));
        TRY(literal(w, "<< /Title "));
        TRY(pdf_text_string(w, tag->title, tag->title_length));
        TRY(literal(w, " /Parent "));
        TRY(pdf_reference(w, object + (m->parent == SIZE_MAX ? 0 : 1 + m->parent)));
        const char *const keys[4] = {"/Prev ", "/Next ", "/First ", "/Last "};
        const size_t links[4] = {m->previous, m->next, m->first, m->last};
        for (size_t i = 0; i < 4; ++i)
        {
            if (links[i] != SIZE_MAX)
            {
                TRY(literal(w, keys[i]));
                TRY(pdf_reference(w, object + 1 + links[i]));
            }
        }
        if (m->descendants)
        {
            TRY(literal(w, "/Count "));
            TRY(integer(w, m->descendants));
            TRY(literal(w, " "));
        }
        const pdf_tag *placed = pdf_tag_of(w, m->tag);
        TRY(literal(w, "/Dest "));
        TRY(pdf_place_write(w, placed->page, placed->at, false));
        TRY(literal(w, ">>\nendobj\n"));
    }
    return LITRYN_OK;
}

static litryn_result pdf_outline_objects(writer *w, size_t object, size_t count)
{
    pdf_mark *marks = NULL;
    TRY(litryn_text_svg_pdf_array(w, count, sizeof(pdf_mark), _Alignof(pdf_mark), (void **)&marks));
    const litryn_result r = pdf_outline_write(w, object, marks, count);
    litryn_text_svg_pdf_array_release(w, marks, count, sizeof(pdf_mark), _Alignof(pdf_mark));
    return r;
}

/* Each Formula's MathML (LANGUAGE §12) as its associated file: a file specification marked a
 * supplement and the MathML as an embedded file of type application/mathml+xml; a formula with no
 * element in the tree (overset, non-printing, hidden) leaves two null objects. */
static litryn_result pdf_mathml_objects(writer *w, size_t object)
{
    size_t k = 0;
    for (size_t t = 0; t < w->file->tags.length; ++t)
    {
        const litryn_text_svg_tag *tag = pdf_element(w, t);
        if (tag->role != LITRYN_TEXT_SVG_ROLE_FORMULA || !tag->mathml_length)
        {
            continue;
        }
        const size_t id = object + 2 * k++;
        TRY(pdf_object(w, id));
        if (!pdf_tag_of(w, t)->used)
        {
            TRY(literal(w, "null\nendobj\n"));
            TRY(pdf_object(w, id + 1));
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
        TRY(pdf_object(w, id + 1));
        TRY(literal(w, "<< /Type /EmbeddedFile /Subtype "));
        TRY(pdf_name(w, "application/mathml+xml"));
        TRY(literal(w, " "));
        TRY(pdf_generated(w, 0, (const unsigned char *)tag->mathml, tag->mathml_length));
    }
    return LITRYN_OK;
}

/* Whether a line's clusters stand by more than one map (text bent onto a path), not one block
 * (upright, or a turned table cell's). */
static bool pdf_line_bent(const litryn_text_display_view *v, size_t line)
{
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, l.page);
    bool first = true;
    litryn_glyph_turn a;
    int64_t origin[2] = {0, 0};
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = litryn_text_display_read_cluster(&records, c);
        litryn_glyph_turn t;
        int64_t at[2];
        if (!litryn_text_display_cluster_turn(litryn_text_display_records_at(v, l.page), &cluster,
                                              &t))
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
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, f->line);
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, l.page);
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = litryn_text_display_read_cluster(&records, c);
        const litryn_layout_unit a = cluster.geometry.inline_start;
        const litryn_layout_unit b = cluster.geometry.inline_end;
        const litryn_layout_unit left = a < b ? a : b;
        const litryn_layout_unit right = a < b ? b : a;
        litryn_glyph_turn t;
        if (w->text_codes[c] == UINT32_MAX || left < f->left || right > f->right ||
            w->order[f->line].repeated ||
            pdf_link_at(w, w->order[f->line].display, cluster.logical_start) != f->link ||
            !litryn_text_display_cluster_turn(litryn_text_display_records_at(v, l.page), &cluster,
                                              &t))
        {
            continue;
        }
        const litryn_layout_unit xs[2] = {left, right};
        const litryn_layout_unit ys[2] = {l.block_start, l.block_end};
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
            TRY(litryn_text_svg_pdf_numbers(w, &corners[0][0], 8));
            TRY(literal(w, " "));
        }
    }
    return LITRYN_OK;
}

/* One annotation over a fragment's extent and its line's box. Rect is the axis-aligned bound; a
 * frame under a turn also gets the real corners in QuadPoints, for readers that honour them, and
 * a link on text bent onto a path one quad for each of its clusters, standing as it does. `key`:
 * its place in the parent tree, for one an element holds. */
static litryn_result pdf_annotation(writer *w, const litryn_text_display_view *v,
                                    const pdf_fragment *f, size_t object, size_t key)
{
    const litryn_glyph_geometry_line line_value = litryn_text_display_line_at(v, f->line);
    const litryn_glyph_geometry_line *line = &line_value;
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
        pdf_user_point(w, v, f->line, (double)at[0] / 4294967296.0, (double)at[1] / 4294967296.0,
                       corners[k]);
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
    TRY(pdf_object(w, object));
    TRY(literal(w, "<< /Type /Annot /Subtype /Link /Border [0 0 0] /F 4 "));
    if (link->tag != SIZE_MAX)
    {
        TRY(literal(w, "/StructParent "));
        TRY(integer(w, key));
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
    TRY(litryn_text_svg_pdf_numbers(w, rect, 4));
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
        TRY(litryn_text_svg_pdf_numbers(w, &corners[0][0], 8));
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
    return literal(w, " >> >>\nendobj\n");
}

/* The annotations of the page just written, its links from `first` on. PDF/X-4 admits no annotation
 * on the page but a trap network's or a printer's mark (ISO 15930-7), so links write none. */
static litryn_result pdf_annotation_objects(writer *w, const litryn_text_display_view *v,
                                            const litryn_vector *fragments, size_t first)
{
    for (size_t i = 0; i < fragments->length && !w->pdfx; ++i)
    {
        const pdf_link link = ((const pdf_link *)w->file->links.data)[first + i];
        const pdf_fragment *f = (const pdf_fragment *)fragments->data + i;
        TRY(pdf_annotation(w, v, f, link.object, link.key));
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
    return litryn_text_svg_append(w, text, pdf_short(text, (size_t)n));
}

/* A part of a placed page's text, each reference to a copied object renumbered from `first`. */
static litryn_result pdf_part(writer *w, const litryn_pdf_page *p, litryn_pdf_part part,
                              size_t first)
{
    size_t at = part.start;
    for (size_t k = 0; k < part.patch_count; ++k)
    {
        const litryn_pdf_patch *x = &p->patches[part.first_patch + k];
        TRY(litryn_text_svg_append(w, (const char *)p->text + at, x->at - at));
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
    return litryn_text_svg_append(w, (const char *)p->text + at, part.start + part.length - at);
}

/* A placed page as a form XObject at `id` (its length at id + 1): its box as the form's box, its
 * rotation as the matrix taking that box to the upright rectangle from the origin, its resources,
 * group and contents; then the objects they reach, from `first`. */
static litryn_result pdf_placed_page(writer *w, size_t id, const litryn_pdf_page *p, size_t first)
{
    TRY(pdf_object(w, id));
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    const size_t start = w->bytes.length;
    TRY(litryn_text_svg_append(w, (const char *)p->content, p->content_length));
    TRY(pdf_stream_end(w, id + 1, start));
    for (size_t k = 0; k < p->object_count; ++k)
    {
        const litryn_pdf_object *o = &p->objects[k];
        TRY(pdf_object(w, first + k));
        TRY(pdf_part(w, p, o->head, first));
        if (o->stream)
        {
            TRY(pdf_stream_open(w, "\nstream\n"));
            TRY(litryn_text_svg_append(w, (const char *)o->data, o->data_length));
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
        size_t from = 0;
        size_t characters = 0;
        size_t step = 1;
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
    TRY(n ? litryn_text_svg_append(w, text, n) : literal(w, "Custom"));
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
    return n > 0 && (size_t)n < sizeof(text) ? litryn_text_svg_append(w, text, (size_t)n)
                                             : LITRYN_ERROR_LIMIT;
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
            TRY(litryn_text_svg_append(w, (const char *)text + from, i - from));
            TRY(literal(w, escape));
            from = i + 1;
        }
    }
    return litryn_text_svg_append(w, (const char *)text + from, length - from);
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
        TRY(litryn_text_svg_append(w, pair, 2));
        TRY(i == 3 || i == 5 || i == 7 || i == 9 ? literal(w, "-") : LITRYN_OK);
    }
    return LITRYN_OK;
}

/* The XMP metadata X-4 requires (ISO 15930-7; ISO 16684-1): the identity as the Info dictionary
 * has it, the dates, the producer, Trapped, the document's and instance's identifier (from the
 * digest of every byte written before it), VersionID and RenditionClass, and GTS_PDFXVersion. */
static litryn_result pdf_metadata(writer *w, size_t object, const unsigned char digest[32])
{
    const litryn_text_svg_pdfx *x = w->pdfx;
    TRY(pdf_object(w, object));
    TRY(literal(w, "<< /Type /Metadata /Subtype /XML /Length "));
    TRY(pdf_reference(w, object + 1));
    TRY(pdf_stream_open(w, ">>\nstream\n"));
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
    return pdf_stream_end(w, object + 1, start);
}

/* What PDF/X-4 writes after every other object: the sRGB profile, the metadata, then the file
 * identifier's 16 bytes in *id. */
static litryn_result pdf_x4_objects(writer *w, size_t metadata, unsigned char id[16])
{
    TRY(pdf_object(w, w->file->srgb_object));
    TRY(literal(w, "<< /N 3 "));
    TRY(pdf_generated(w, 0, litryn_srgb_profile, sizeof(litryn_srgb_profile)));
    unsigned char digest[32];
    TRY(litryn_resource_digest(w->bytes.data, w->bytes.length, digest));
    memcpy(id, digest, 16);
    return pdf_metadata(w, metadata, digest);
}

/* An effect's raster at object `id`, its length at id + 1, its soft mask at id + 2 and that one's
 * length at id + 3, from its PNG alone, nothing decoded. The mask is the PNG's own zlib stream,
 * whose rows read as grey are the pixels' alpha (litryn_effect_pixels_paint). The image is the
 * paint alone, one pixel of its three samples in the image's space (DeviceRGB, PDF/X-4's sRGB):
 * an image and its soft mask each fill the unit square whatever their sizes (PDF 32000-1 11.6.5.3),
 * so a reader paints that one colour under the mask's alpha, the decoded pixels exactly. It is not
 * smoothed (one pixel is the same colour either way), unfiltered (three bytes) and every effect
 * image has its mask, an opaque one too (it paints the same). */
static litryn_result pdf_effect_image(writer *w, const litryn_text_svg_image *im, size_t profile,
                                      size_t *object)
{
    size_t id = 0;
    TRY(pdf_take(w, 4, &id));
    *object = id;
    const litryn_effect_pixels png = {.png = (unsigned char *)im->encoded, .png_bytes = im->bytes};
    unsigned rgb[3];
    litryn_png_look look;
    TRY(litryn_effect_pixels_paint(&png, im->width, im->height, rgb));
    TRY(litryn_png_look_read(im->encoded, im->bytes, &look));
    const char paint[3] = {(char)rgb[0], (char)rgb[1], (char)rgb[2]};
    TRY(pdf_object(w, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace "));
    TRY(pdf_image_space(w, &im->colour, false, profile));
    TRY(literal(w, " /BitsPerComponent 8 /SMask "));
    TRY(pdf_reference(w, id + 2));
    TRY(literal(w, "/Length "));
    TRY(pdf_reference(w, id + 1));
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    size_t start = w->bytes.length;
    TRY(litryn_text_svg_append(w, paint, sizeof(paint)));
    TRY(pdf_stream_end(w, id + 1, start));
    TRY(pdf_object(w, id + 2));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
    TRY(integer(w, im->width));
    TRY(literal(w, " /Height "));
    TRY(integer(w, im->height));
    TRY(literal(w, " /ColorSpace /DeviceGray /BitsPerComponent 8"));
    TRY(pdf_flate_parameters(w, 1, 8, im->width));
    TRY(literal(w, pdf_interpolate(w, true)));
    TRY(pdf_reference(w, id + 3));
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    start = w->bytes.length;
    TRY(litryn_png_data_each(im->encoded, im->bytes, &look, pdf_sink, w));
    return pdf_stream_end(w, id + 3, start);
}

/* The page's transparency groups and masks: a stream each, numbered with two objects, and which of
 * them its masks are; until pdf_page_forms_release. */
static litryn_result pdf_page_forms_open(writer *w, const litryn_text_svg_graphic *graphics,
                                         size_t count)
{
    pdf_file *f = w->file;
    w->first_form = w->next_form = f->forms.length;
    const size_t forms = litryn_text_svg_scope_forms(graphics, count);
    const size_t masks = litryn_text_svg_page_masks(graphics, count);
    if (!forms)
    {
        return LITRYN_OK;
    }
    TRY(litryn_text_svg_pdf_array(w, forms, sizeof(litryn_vector), _Alignof(litryn_vector),
                                  (void **)&w->forms));
    w->form_count = forms;
    memset(w->forms, 0, forms * sizeof(litryn_vector));
    TRY(litryn_text_svg_pdf_array(w, masks, sizeof(size_t), _Alignof(size_t),
                                  (void **)&w->page_masks));
    w->page_mask_room = masks;
    size_t object = 0;
    TRY(pdf_take(w, forms * 2, &object));
    for (size_t i = 0, k = 0; i < count; ++i)
    {
        const bool mask = graphics[i].op == LITRYN_TEXT_SVG_MASK_OPEN;
        if (!mask && !(graphics[i].op == LITRYN_TEXT_SVG_OPEN && scope_group(&graphics[i].scope)))
        {
            continue;
        }
        TRY(litryn_vector_init(&w->forms[k], w->bytes.allocator, 1, 1));
        const pdf_form form = {.object = object + 2 * k++,
                               .first_item = SIZE_MAX,
                               .last_item = SIZE_MAX,
                               .mask = mask,
                               .inked = !mask && graphics[i].scope.ink_group};
        TRY(litryn_text_svg_pdf_push(w, &f->forms, &form));
    }
    return LITRYN_OK;
}

static void pdf_page_forms_release(writer *w)
{
    while (w->stream_depth) /* A page that failed may still hold the writer's vector. */
    {
        pdf_pop_form(w);
    }
    for (size_t i = 0; i < w->form_count; ++i)
    {
        w->temporary_bytes -= w->forms[i].capacity;
        litryn_vector_destroy(&w->forms[i]);
    }
    litryn_text_svg_pdf_array_release(w, w->forms, w->form_count, sizeof(litryn_vector),
                                      _Alignof(litryn_vector));
    litryn_text_svg_pdf_array_release(w, w->page_masks, w->page_mask_room, sizeof(size_t),
                                      _Alignof(size_t));
    w->forms = NULL;
    w->page_masks = NULL;
    w->form_count = w->page_mask_count = w->page_mask_room = w->effect_depth = w->mask_depth = 0;
}

/* One form, its box found (litryn_text_svg_scope_regions), and its name in the resources. */
static litryn_result pdf_form_write(writer *w, size_t form, const double box[4])
{
    pdf_file *f = w->file;
    const pdf_form kept = *pdf_form_of(w, form);
    const litryn_vector *stream = &w->forms[form - w->first_form];
    TRY(pdf_object(w, kept.object));
    TRY(literal(w, "<< /Type /XObject /Subtype /Form /FormType 1 "));
    TRY(pdf_bbox(w, box, 0, 1000));
    TRY(literal(w, "/Group << /S /Transparency /I true "));
    if (!kept.inked)
    {
        TRY(literal(w, "/CS "));
        TRY(literal(w, pdf_blend_space(w)));
        TRY(literal(w, " "));
    }
    TRY(literal(w, ">> /Resources 3 0 R "));
    if (kept.mcids)
    {
        const pdf_parent parent = {form, false};
        TRY(literal(w, "/StructParents "));
        TRY(integer(w, f->page_count + f->parents.length));
        TRY(literal(w, " "));
        TRY(litryn_text_svg_pdf_push(w, &f->parents, &parent));
    }
    return pdf_generated(w, kept.object + 1, stream->data, stream->length);
}

/* The page's forms, its graphics [first, end). */
static litryn_result pdf_form_objects(writer *w, const litryn_text_display_view *v, size_t first,
                                      size_t end)
{
    double *boxes = NULL;
    size_t *masks = NULL;
    TRY(litryn_text_svg_pdf_array(w, w->form_count, 4 * sizeof(double), _Alignof(double),
                                  (void **)&boxes));
    litryn_result r = litryn_text_svg_pdf_array(w, w->page_mask_room, sizeof(size_t),
                                                _Alignof(size_t), (void **)&masks);
    r = r == LITRYN_OK && w->form_count
            ? litryn_text_svg_scope_regions(w, v, first, end, masks, boxes, w->form_count)
            : r;
    for (size_t i = 0; r == LITRYN_OK && i < w->form_count; ++i)
    {
        r = pdf_form_write(w, w->first_form + i, &boxes[i * 4]);
    }
    litryn_text_svg_pdf_array_release(w, masks, w->page_mask_room, sizeof(size_t),
                                      _Alignof(size_t));
    litryn_text_svg_pdf_array_release(w, boxes, w->form_count, 4 * sizeof(double),
                                      _Alignof(double));
    return r;
}

/* One display line, each run in its marked-content sequence. */
static litryn_result pdf_line_show(writer *w, litryn_text_display_records_reader *reader,
                                   size_t line, hb_font_t **fonts, hb_draw_funcs_t *draw)
{
    const litryn_glyph_geometry_line placed =
        litryn_text_display_page_line(reader->view, w->current_page - w->first_page, line);
    const pdf_line_order *o = w->line_order;
    TRY(litryn_text_svg_pdf_line_order(w, reader, &placed, w->line_order));
    pdf_show show = {.block = SIZE_MAX};
    for (size_t r = 0; r < o->run_count; ++r)
    {
        const pdf_run *run = &o->runs[r];
        size_t item = SIZE_MAX;
        TRY(run->reads ? pdf_sequence_open(w, line, &run->key, run->logical, &item)
                       : literal(w, "/Artifact BMC\n"));
        if (item != SIZE_MAX && run->least < pdf_item_of(w, item)->key)
        {
            pdf_item_of(w, item)->key =
                run->least; /* A right-to-left run reads from its far end. */
        }
        for (size_t k = run->first; k < run->end; ++k)
        {
            if (k == run->span && run->key.formula != SIZE_MAX)
            {
                /* The glyphs reading as the formula's text, in a span that replaces it with the
                 * notation (ISO 32000-1 14.9.4). Maths broken across lines reads as its whole
                 * notation where it starts, and as nothing where it continues, as a hyphenated
                 * word reads once. */
                const litryn_text_svg_formula *f = &w->structure->formulas[run->key.formula];
                const bool starts = run->logical == f->logical_start;
                litryn_text_svg_pdf_show_span(&show, f->text, starts ? f->text_length : 0);
            }
            TRY(litryn_text_svg_pdf_show(w, &show, reader, o->order[k], fonts, draw));
        }
        TRY(litryn_text_svg_pdf_show_end(w, &show));
        TRY(literal(w, "EMC\n"));
    }
    w->work.glyphs += placed.glyph_count;
    return LITRYN_OK;
}

/* A JPEG as an image: the file's exact bytes, decoded by the reader (no soft mask: it is opaque).
 */
static litryn_result pdf_jpeg(writer *w, const litryn_text_svg_image *im, size_t profile,
                              size_t *object)
{
    size_t id = 0;
    TRY(pdf_take(w, 2, &id));
    *object = id;
    static const char *const spaces[] = {"", " /ColorSpace /DeviceGray", "", "",
                                         " /ColorSpace /DeviceCMYK"};
    TRY(pdf_object(w, id));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
    TRY(integer(w, im->width));
    TRY(literal(w, " /Height "));
    TRY(integer(w, im->height));
    if (im->colour.space == LITRYN_IMAGE_ICC)
    {
        TRY(literal(w, " /ColorSpace [/ICCBased "));
        TRY(pdf_reference(w, profile));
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    const size_t start = w->bytes.length;
    TRY(litryn_text_svg_append(w, (const char *)im->encoded, im->bytes));
    return pdf_stream_end(w, id + 1, start);
}

/* A PNG: its own zlib stream when its rows can be shown as they are stored, else its decoded pixels
 * compressed, with a soft mask only when a pixel is not opaque; grey one channel. */
static litryn_result pdf_png(writer *w, const litryn_text_svg_image *im, size_t profile,
                             size_t *object)
{
    litryn_png_look look;
    const bool direct = png_direct(im, &look);
    const bool grey = look.depth && (look.colour_type == 0 || look.colour_type == 4);
    bool opaque = true;
    for (size_t pixel = 3; !direct && opaque && pixel < im->pixel_bytes; pixel += 4)
    {
        opaque = im->rgba[pixel] == 255;
    }
    const size_t colours = direct ? (look.colour_type == 2 ? 3 : 1) : grey ? 1 : 3;
    const unsigned depth = direct ? look.depth : 8;
    size_t id = 0;
    TRY(pdf_take(w, opaque ? 2 : 4, &id));
    *object = id;
    TRY(pdf_object(w, id));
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
            TRY(litryn_text_svg_append(w, pair, 2));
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    size_t start = w->bytes.length;
    TRY(direct ? litryn_png_data_each(im->encoded, im->bytes, &look, pdf_sink, w)
               : pdf_plane(w, im, colours, false, NULL));
    TRY(pdf_stream_end(w, id + 1, start));
    if (opaque)
    {
        return LITRYN_OK;
    }
    TRY(pdf_object(w, id + 2));
    TRY(literal(w, "<< /Type /XObject /Subtype /Image /Width "));
    TRY(integer(w, im->width));
    TRY(literal(w, " /Height "));
    TRY(integer(w, im->height));
    TRY(literal(w, " /ColorSpace /DeviceGray /BitsPerComponent 8"));
    TRY(pdf_flate_parameters(w, 1, 8, im->width));
    TRY(literal(w, pdf_interpolate(w, im->interpolate)));
    TRY(pdf_reference(w, id + 3));
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    start = w->bytes.length;
    TRY(pdf_plane(w, im, 1, true, NULL));
    return pdf_stream_end(w, id + 3, start);
}

/* A placed PDF page read again for output, its objects packaged (pdf.h), within the storage the
 * writer has left, and its form. The graph read the same page and admitted it. */
static litryn_result pdf_placed(writer *w, const litryn_text_svg_image *im, pdf_image *image)
{
    litryn_pdf_refusal why;
    litryn_pdf_page page;
    TRY(litryn_pdf_page_read(w->bytes.allocator, im->encoded, im->bytes, im->pdf_page,
                             (litryn_pdf_box)im->pdf_box,
                             w->limits.storage_bytes - w->temporary_bytes, true, &page, &why));
    const size_t held = page.text_capacity + page.content_capacity +
                        page.object_capacity * sizeof(litryn_pdf_object) +
                        page.patch_capacity * sizeof(litryn_pdf_patch);
    size_t objects = 0;
    litryn_result r = litryn_text_svg_pdf_charge(w, held);
    const bool charged = r == LITRYN_OK;
    r = charged ? pdf_take(w, 2, &image->object) : r;
    r = r == LITRYN_OK ? pdf_take(w, page.object_count, &objects) : r;
    r = r == LITRYN_OK ? pdf_placed_page(w, image->object, &page, objects) : r;
    image->size[0] = page.size[0];
    image->size[1] = page.size[1];
    w->temporary_bytes -= charged ? held : 0;
    litryn_pdf_page_release(w->bytes.allocator, &page);
    return r;
}

static bool pdf_image_valid(const litryn_text_svg_image *im)
{
    litryn_tiff_header tiff;
    litryn_png_look look;
    unsigned paint[3];
    switch (im->format)
    {
        case LITRYN_TEXT_SVG_PDF:
            return im->pdf_page != 0;
        case LITRYN_TEXT_SVG_TIFF:
            return tiff_record(im, &tiff);
        case LITRYN_TEXT_SVG_JPEG:
            return im->width && im->height &&
                   (im->components == 1 || im->components == 3 || im->components == 4);
        case LITRYN_TEXT_SVG_DRAWING:
            return false;
        case LITRYN_TEXT_SVG_PNG:
            break;
    }
    if (!im->width || !im->height || im->height > SIZE_MAX / 4 / im->width)
    {
        return false;
    }
    if (im->interpolate)
    {
        const litryn_effect_pixels png = {.png = (unsigned char *)im->encoded,
                                          .png_bytes = im->bytes};
        return litryn_effect_pixels_paint(&png, im->width, im->height, paint) == LITRYN_OK;
    }
    return im->rgba ? im->pixel_bytes == (size_t)im->width * im->height * 4 : png_direct(im, &look);
}

/* An image's objects, its ICC profile's first. */
static litryn_result pdf_image_write(writer *w, const litryn_text_svg_image *im, pdf_image *image)
{
    if (!pdf_image_valid(im))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (im->format == LITRYN_TEXT_SVG_PDF)
    {
        return pdf_placed(w, im, image);
    }
    size_t profile = 0;
    if (im->colour.space == LITRYN_IMAGE_ICC)
    {
        TRY(pdf_take(w, 2, &profile));
        TRY(pdf_image_profile(w, profile, im));
    }
    return im->format == LITRYN_TEXT_SVG_JPEG   ? pdf_jpeg(w, im, profile, &image->object)
           : im->format == LITRYN_TEXT_SVG_TIFF ? pdf_tiff(w, im, profile, &image->object)
           : im->interpolate                    ? pdf_effect_image(w, im, profile, &image->object)
                                                : pdf_png(w, im, profile, &image->object);
}

static bool pdf_image_same(const writer *w, size_t index, const void *key)
{
    const pdf_image *a = (const pdf_image *)w->file->images.data + index;
    const pdf_image *b = key;
    return a->format == b->format && a->interpolate == b->interpolate && a->bytes == b->bytes &&
           !memcmp(a->digest, b->digest, sizeof(a->digest)) && a->pdf_page == b->pdf_page &&
           a->pdf_box == b->pdf_box;
}

/* An object by the name the shared resources give it, `name` and a number. */
static litryn_result pdf_xobject_entry(writer *w, const char *name, size_t number, size_t object)
{
    TRY(literal(w, name));
    TRY(integer(w, number));
    TRY(literal(w, " "));
    return pdf_reference(w, object);
}

static litryn_result pdf_xobject_name(writer *w, const char *name, size_t number, size_t object)
{
    const pdf_aside aside = pdf_aside_begin(w, &w->file->xobjects);
    return pdf_aside_end(w, &aside, pdf_xobject_entry(w, name, number, object));
}

/* An image's number: one image however often it is placed, by its format, its file's digest, its
 * smoothing and a PDF's page and box, written where it is first. */
static litryn_result pdf_image_find(writer *w, const litryn_text_svg_image *im, size_t *number)
{
    pdf_file *f = w->file;
    pdf_image image = {.format = im->format,
                       .interpolate = im->interpolate,
                       .bytes = im->bytes,
                       .pdf_page = im->pdf_page,
                       .pdf_box = im->pdf_box};
    memcpy(image.digest, im->digest, sizeof(image.digest));
    litryn_u64 hash = 0;
    for (size_t k = 0; k < sizeof(hash); ++k)
    {
        hash = hash << 8 | im->digest[k];
    }
    TRY(litryn_text_svg_pdf_find(w, &f->image_table, hash ^ im->pdf_page, pdf_image_same, &image,
                                 number));
    if (*number < f->images.length)
    {
        return LITRYN_OK;
    }
    TRY(pdf_image_write(w, im, &image));
    TRY(pdf_xobject_name(w, "/im", *number, image.object));
    return litryn_text_svg_pdf_push(w, &f->images, &image);
}

/* What the page's graphics [first, end) name: their images, gradient strokes and shadings, each
 * written or kept for the shared resources. */
static litryn_result pdf_page_names(writer *w, size_t first, size_t end)
{
    pdf_file *f = w->file;
    for (size_t i = first; i < end; ++i)
    {
        const litryn_text_svg_graphic *g = &w->graphics[i];
        w->graphic_names[i] = SIZE_MAX;
        if (gradient_stroke(g))
        {
            size_t object = 0;
            w->graphic_names[i] = f->stroke_count++;
            TRY(pdf_take(w, 2, &object));
            TRY(pdf_stroke_form(w, object, g));
            TRY(pdf_xobject_name(w, "/s", w->graphic_names[i], object));
        }
        else if (g->image.encoded)
        {
            TRY(g->image.format == LITRYN_TEXT_SVG_DRAWING
                    ? LITRYN_OK
                    : pdf_image_find(w, &g->image, &w->graphic_names[i]));
        }
        else if (g->op == LITRYN_TEXT_SVG_PAINT && g->gradient.count && !g->line && !g->outlined)
        {
            w->graphic_names[i] = f->shading_count++;
            const pdf_aside aside = pdf_aside_begin(w, &f->shadings);
            TRY(pdf_aside_end(w, &aside, pdf_shading(w, g, w->graphic_names[i])));
        }
    }
    return LITRYN_OK;
}

/* Page `p` of those being written and its content: its graphics [first, end), its rules from
 * `rules` on and its links, the file's from `first_link` on. */
static litryn_result pdf_page_write(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                    hb_draw_funcs_t *draw, size_t p, size_t first, size_t end,
                                    size_t rules, const litryn_vector *links, size_t first_link)
{
    const litryn_page_box *box = &v->page_boxes[p];
    const double width = (double)box->paper_width / 4294967296.0 * 72;
    const double height = (double)box->paper_height / 4294967296.0 * 72;
    /* Lower left and upper right, y up: the left and bottom edges, then the right and top. */
    double reach[2][4];
    for (size_t k = 0; k < 4; ++k)
    {
        reach[0][k] = (double)w->bleed[p].media[k] / 4294967296.0 * 72;
        reach[1][k] = (double)w->bleed[p].bleed[k] / 4294967296.0 * 72;
    }
    const double trim[] = {0, 0, width, height};
    const double media[] = {-reach[0][3], -reach[0][2], width + reach[0][1], height + reach[0][0]};
    const double bled[] = {-reach[1][3], -reach[1][2], width + reach[1][1], height + reach[1][0]};
    const size_t page = w->first_page + p;
    const size_t id = pdf_page_object(page);
    TRY(pdf_object(w, id));
    TRY(literal(w, "<< /Type /Page /Parent 2 0 R /Resources 3 0 R /StructParents "));
    TRY(integer(w, page));
    TRY(literal(w, " /MediaBox ["));
    TRY(litryn_text_svg_pdf_numbers(w, media, 4));
    TRY(literal(w, "] /CropBox ["));
    TRY(litryn_text_svg_pdf_numbers(w, media, 4));
    TRY(literal(w, "] /BleedBox ["));
    TRY(litryn_text_svg_pdf_numbers(w, bled, 4));
    TRY(literal(w, "] /TrimBox ["));
    TRY(litryn_text_svg_pdf_numbers(w, trim, 4));
    TRY(literal(w, "] /Contents "));
    TRY(pdf_reference(w, id + 1));
    /* A page that blends is itself a transparency group, in the blend space. */
    bool blends = false;
    for (size_t k = first; k < end; ++k)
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
    if (links->length && !w->pdfx)
    {
        TRY(literal(w, "/Annots ["));
        for (size_t a = 0; a < links->length; ++a)
        {
            TRY(pdf_reference(w, ((const pdf_link *)w->file->links.data)[first_link + a].object));
        }
        TRY(literal(w, "] /Tabs /S "));
    }
    TRY(literal(w, ">>\nendobj\n"));
    TRY(pdf_object(w, id + 1));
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
        TRY(literal(w, w->file->profile_object ? "0 0 0 0 k 0 0 " : "1 1 1 rg 0 0 "));
        TRY(number(w, width / 72));
        TRY(literal(w, " "));
        TRY(number(w, height / 72));
        TRY(literal(w, " re f\n"));
    }
    TRY(litryn_text_svg_pdf_color(w, 0, &litryn_text_svg_black_ink, false));
    /* The page's units in the order text is written (OUTPUT "PDF text order"): each line's
     * glyphs shown in its fonts (OUTPUT "PDF fonts"), in the marked content its text reads in
     * (OUTPUT "Tagged PDF profile"), then its rules. */
    size_t units = 0;
    litryn_text_display_records_reader records = litryn_text_display_read_records(v, p);
    TRY(litryn_text_svg_pdf_page_order(w, v, p, first, rules, w->line_rank, w->units, &units));
    for (size_t u = 0; u < units; ++u)
    {
        const pdf_unit *unit = &w->units[u];
        if (unit->kind == PDF_UNIT_GRAPHIC)
        {
            TRY(pdf_graphic(w, &w->graphics[unit->index], unit->index));
            continue;
        }
        if (unit->kind == PDF_UNIT_LINE)
        {
            TRY(pdf_line_show(w, &records, unit->index, fonts, draw));
        }
        if (unit->rule_end > unit->rule_first)
        {
            size_t rule = unit->rule_first;
            TRY(literal(w, "/Artifact BMC\n"));
            const size_t line = unit->kind == PDF_UNIT_LINE ? unit->index : SIZE_MAX;
            TRY(litryn_text_svg_rules_through(w, v, fonts, p, line, &rule));
            TRY(literal(w, "EMC\n"));
        }
    }
    TRY(literal(w, "Q\n"));
    return pdf_body_end(w, id + 2);
}

/* Page `p` of those being written, what it names before it, its forms and its annotations after. */
static litryn_result pdf_page(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                              hb_draw_funcs_t *draw, size_t p, size_t first, size_t end,
                              size_t rules)
{
    pdf_file *f = w->file;
    w->page_mcid = 0;
    w->current_page = w->first_page + p;
    TRY(litryn_text_svg_pdf_push(w, &f->page_items, &f->items.length));
    TRY(pdf_page_names(w, first, end));
    const size_t first_link = f->links.length;
    litryn_vector links;
    TRY(litryn_vector_init(&links, w->bytes.allocator, sizeof(pdf_fragment),
                           _Alignof(pdf_fragment)));
    litryn_result r = pdf_page_links(w, v, p, &links);
    r = r == LITRYN_OK ? pdf_page_forms_open(w, w->graphics + first, end - first) : r;
    r = r == LITRYN_OK ? pdf_page_write(w, v, fonts, draw, p, first, end, rules, &links, first_link)
                       : r;
    r = r == LITRYN_OK ? pdf_form_objects(w, v, first, end) : r;
    r = r == LITRYN_OK ? pdf_annotation_objects(w, v, &links, first_link) : r;
    pdf_page_forms_release(w);
    litryn_text_svg_pdf_list_release(w, &links);
    return r;
}

/* The shadings of the texts' gradients the pages were the first to paint with (LANGUAGE §5), each
 * gradient and frame box once. */
static litryn_result pdf_text_shadings(writer *w)
{
    pdf_file *f = w->file;
    for (; f->shades_written < w->text_shade_count; ++f->shades_written)
    {
        const size_t k = f->shades_written;
        const pdf_aside aside = pdf_aside_begin(w, &f->text_shadings);
        litryn_result r = literal(w, "/tg");
        r = r == LITRYN_OK ? integer(w, k) : r;
        r = r == LITRYN_OK ? literal(w, " ") : r;
        r = r == LITRYN_OK ? pdf_shading_dictionary(w, &w->text_shades[k].g) : r;
        TRY(pdf_aside_end(w, &aside, r));
    }
    return LITRYN_OK;
}

static litryn_result pdf_pages(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                               hb_draw_funcs_t *draw)
{
    for (size_t p = 0; p < v->page_count; ++p)
    {
        for (size_t k = 0; k < 4; ++k)
        {
            if (w->bleed[p].bleed[k] < 0 || w->bleed[p].media[k] < w->bleed[p].bleed[k])
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    TRY(pdf_text_index(w, v));
    TRY(pdf_plan(w, v));
    TRY(litryn_text_svg_pdf_fonts_read(w, v, fonts));
    TRY(litryn_text_svg_pdf_order_plan(w, v));
    TRY(pdf_tags_read(w, v));
    size_t graphic = 0;
    size_t rule = 0;
    for (size_t p = 0; p < v->page_count; ++p)
    {
        const size_t first = graphic;
        while (graphic < w->graphic_count && w->graphics[graphic].page == p)
        {
            ++graphic;
        }
        TRY(pdf_page(w, v, fonts, draw, p, first, graphic, rule));
        while (rule < v->rule_count && litryn_text_display_rule_at(v, rule).page == p)
        {
            ++rule;
        }
    }
    return pdf_text_shadings(w);
}

litryn_result litryn_text_svg_pdf_write_pages(writer *w, const litryn_text_display_view *v,
                                              hb_font_t **fonts, hb_draw_funcs_t *draw)
{
    pdf_file *f = w->file;
    if (!w->bleed || !v->page_count || v->page_count > f->page_count - f->pages_written)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    w->first_page = f->pages_written;
    const litryn_result r = pdf_pages(w, v, fonts, draw);
    pdf_pages_release(w);
    for (size_t k = 0; k < w->text_shade_count; ++k)
    {
        w->text_shades[k].gradient = 0; /* Its number was those pages'. */
    }
    f->pages_written += r == LITRYN_OK ? v->page_count : 0;
    return r;
}

/* The resources every page and form shares. */
static litryn_result pdf_resources(writer *w)
{
    const pdf_file *f = w->file;
    TRY(pdf_object(w, PDF_RESOURCES));
    TRY(literal(w, "<< "));
    if (f->states.length || f->overprints || f->overprint_fill || f->overprint_stroke)
    {
        /* Overprinting paint's state (LANGUAGE §5), the fill's or the stroke's alone for stroked
         * text whose inks differ, then groups' opacity and masks. */
        TRY(literal(w, "/ExtGState << "));
        TRY(literal(w,
                    f->overprints ? "/ov << /Type /ExtGState /OP true /op true /OPM 1 >> " : ""));
        TRY(literal(w, f->overprint_fill ? "/ovf << /Type /ExtGState /OP false /op true /OPM 1 >> "
                                         : ""));
        TRY(literal(w, f->overprint_stroke
                           ? "/ovs << /Type /ExtGState /OP true /op false /OPM 1 >> "
                           : ""));
        TRY(litryn_text_svg_append(w, f->states.data, f->states.length));
        TRY(literal(w, ">> "));
    }
    TRY(pdf_color_spaces(w));
    TRY(literal(w, "/XObject << "));
    for (size_t i = 0; i < f->forms.length; ++i)
    {
        TRY(pdf_xobject_entry(w, "/f", i, pdf_form_of(w, i)->object));
    }
    TRY(litryn_text_svg_append(w, f->xobjects.data, f->xobjects.length));
    TRY(literal(w, ">> "));
    if (f->shadings.length || f->text_shadings.length)
    {
        TRY(literal(w, "/Shading << "));
        TRY(litryn_text_svg_append(w, f->shadings.data, f->shadings.length));
        TRY(litryn_text_svg_append(w, f->text_shadings.data, f->text_shadings.length));
        TRY(literal(w, ">> "));
    }
    TRY(litryn_text_svg_pdf_font_resources(w));
    return literal(w, ">>\nendobj\n");
}

static litryn_result pdf_catalog(writer *w, const pdf_ends *ends)
{
    const litryn_text_svg_structure *q = w->structure;
    TRY(pdf_object(w, PDF_CATALOG));
    TRY(literal(w, "<< /Type /Catalog /Pages 2 0 R /Dests "));
    TRY(pdf_reference(w, ends->destinations));
    bool properties = false; /* Structure elements with user properties (PDF 32000-1 14.7.1). */
    for (size_t t = 0; t < w->file->tags.length; ++t)
    {
        properties |= pdf_element(w, t)->continues;
    }
    TRY(literal(w, properties ? "/MarkInfo << /Marked true /UserProperties true >> /StructTreeRoot "
                              : "/MarkInfo << /Marked true >> /StructTreeRoot "));
    TRY(pdf_reference(w, ends->structure));
    if (q && q->identity_length[0])
    {
        TRY(literal(w, "/ViewerPreferences << /DisplayDocTitle true >> "));
    }
    if (q && q->page_label_count)
    {
        TRY(page_labels(w, q->page_labels, q->page_label_count));
    }
    if (ends->outlines)
    {
        TRY(literal(w, "/Outlines "));
        TRY(pdf_reference(w, ends->outlines));
    }
    if (w->file->profile_object)
    {
        /* The CMYK profile (LANGUAGE §5) characterises DeviceCMYK: the output intent. */
        TRY(literal(w, "/OutputIntents [<< /Type /OutputIntent /S /GTS_PDFX "
                       "/OutputConditionIdentifier (Custom) /DestOutputProfile "));
        TRY(pdf_reference(w, w->file->profile_object));
        TRY(w->pdfx ? pdf_intent_info(w) : LITRYN_OK);
        TRY(literal(w, ">>] "));
    }
    if (ends->metadata)
    {
        TRY(literal(w, "/Metadata "));
        TRY(pdf_reference(w, ends->metadata));
    }
    if (q && q->language)
    {
        TRY(literal(w, "/Lang "));
        TRY(pdf_language(w, q->language, q->language_length));
    }
    TRY(literal(w, ">>\nendobj\n"));
    TRY(pdf_object(w, PDF_PAGE_TREE));
    TRY(literal(w, "<< /Type /Pages /Count "));
    TRY(integer(w, w->file->page_count));
    TRY(literal(w, " /Kids ["));
    for (size_t p = 0; p < w->file->page_count; ++p)
    {
        TRY(pdf_reference(w, pdf_page_object(p)));
    }
    return literal(w, "] >>\nendobj\n");
}

/* The document's identity; in PDF/X-4 what that identifies itself by too. */
static litryn_result pdf_information(writer *w, size_t object)
{
    static const char *const keys[4] = {"/Title ", "/Author ", "/Subject ", "/Keywords "};
    const unsigned char *const *identity = w->pdfx ? w->pdfx->identity : w->structure->identity;
    const size_t *lengths = w->pdfx ? w->pdfx->identity_length : w->structure->identity_length;
    TRY(pdf_object(w, object));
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
    return literal(w, ">>\nendobj\n");
}

/* The numbers of what is written once every page is. */
static litryn_result pdf_ends_take(writer *w, pdf_ends *ends, size_t *marks)
{
    const litryn_text_svg_structure *q = w->structure;
    *ends = (pdf_ends){0};
    TRY(pdf_take(w, 1, &ends->destinations));
    TRY(pdf_take(w, 3 + w->file->tags.length, &ends->structure));
    bool identified = w->pdfx != NULL;
    for (size_t i = 0; q && i < 4; ++i)
    {
        identified = identified || q->identity_length[i];
    }
    TRY(identified ? pdf_take(w, 1, &ends->info) : LITRYN_OK);
    *marks = pdf_mark_count(w);
    TRY(*marks ? pdf_take(w, 1 + *marks, &ends->outlines) : LITRYN_OK);
    size_t formulas = 0;
    for (size_t t = 0; !w->pdfx && t < w->file->tags.length; ++t)
    {
        const litryn_text_svg_tag *tag = pdf_element(w, t);
        formulas += tag->role == LITRYN_TEXT_SVG_ROLE_FORMULA && tag->mathml_length;
    }
    TRY(formulas ? pdf_take(w, 2 * formulas, &ends->mathml) : LITRYN_OK);
    return w->pdfx ? pdf_take(w, 2, &ends->metadata) : LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_write_end(writer *w, hb_font_t **fonts)
{
    const pdf_file *f = w->file;
    const litryn_text_svg_structure *q = w->structure;
    if (f->pages_written != f->page_count ||
        (q ? q->page_pictures > q->tag_count || q->tag_count - q->page_pictures != f->document_tags
           : f->document_tags != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_text_svg_pdf_font_objects(w, fonts));
    pdf_ends ends;
    size_t marks = 0;
    TRY(pdf_ends_take(w, &ends, &marks));
    TRY(pdf_destination_objects(w, &ends));
    TRY(pdf_structure_objects(w, &ends));
    TRY(ends.info ? pdf_information(w, ends.info) : LITRYN_OK);
    if (f->profile_object)
    {
        /* The profile's bytes as they are: an ICC stream of four components. */
        TRY(pdf_object(w, f->profile_object));
        TRY(literal(w, "<< /N 4 /Alternate /DeviceCMYK "));
        TRY(pdf_generated(w, f->profile_object + 1, w->inks->cmyk_profile,
                          w->inks->cmyk_profile_length));
    }
    TRY(marks ? pdf_outline_objects(w, ends.outlines, marks) : LITRYN_OK);
    TRY(ends.mathml ? pdf_mathml_objects(w, ends.mathml) : LITRYN_OK);
    TRY(pdf_resources(w));
    TRY(pdf_catalog(w, &ends));
    /* Every object so far is written; what X-4 writes after them, and the cross-reference stream,
     * stay in place. */
    TRY(pdf_pack_end(w));
    unsigned char file_id[16];
    TRY(w->pdfx ? pdf_x4_objects(w, ends.metadata, file_id) : LITRYN_OK);
    const size_t xref = w->bytes.length;
    TRY(pdf_xref_stream(w, ends.info, w->pdfx ? file_id : NULL));
    TRY(literal(w, "startxref\n"));
    TRY(integer(w, xref));
    return literal(w, "\n%%EOF\n");
}

/* The lists a file keeps, each with its elements' size. */
static litryn_result pdf_lists_open(pdf_file *f, litryn_allocator a)
{
    const struct
    {
        litryn_vector *list;
        size_t size, alignment;
    } lists[] = {{&f->objects, sizeof(pdf_place), _Alignof(pdf_place)},
                 {&f->pack.values, 1, 1},
                 {&f->states, 1, 1},
                 {&f->xobjects, 1, 1},
                 {&f->shadings, 1, 1},
                 {&f->text_shadings, 1, 1},
                 {&f->texts, sizeof(pdf_text), _Alignof(pdf_text)},
                 {&f->text_bytes, 1, 1},
                 {&f->images, sizeof(pdf_image), _Alignof(pdf_image)},
                 {&f->forms, sizeof(pdf_form), _Alignof(pdf_form)},
                 {&f->items, sizeof(pdf_item), _Alignof(pdf_item)},
                 {&f->links, sizeof(pdf_link), _Alignof(pdf_link)},
                 {&f->parents, sizeof(pdf_parent), _Alignof(pdf_parent)},
                 {&f->page_items, sizeof(size_t), _Alignof(size_t)},
                 {&f->tags, sizeof(pdf_tag), _Alignof(pdf_tag)},
                 {&f->pictures, sizeof(litryn_text_svg_tag), _Alignof(litryn_text_svg_tag)},
                 {&f->destinations, sizeof(pdf_destination), _Alignof(pdf_destination)}};

    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        TRY(litryn_vector_init(lists[i].list, a, lists[i].size, lists[i].alignment));
    }
    return LITRYN_OK;
}

litryn_result litryn_text_svg_pdf_open_file(writer *w, size_t pages)
{
    const litryn_allocator a = w->bytes.allocator;
    if (!pages || pages > SIZE_MAX / 3 - PDF_FIRST_PAGE)
    {
        return pages ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(litryn_text_svg_pdf_array(w, 1, sizeof(pdf_file), _Alignof(pdf_file), (void **)&w->file));
    pdf_file *f = w->file;
    memset(f, 0, sizeof(*f));
    f->page_count = pages;
    f->pack.packing = true;
    TRY(pdf_lists_open(f, a));
    TRY(litryn_vector_init(&w->body, a, 1, 1));
    TRY(litryn_vector_init(&w->deflated, a, 1, 1));
    TRY(litryn_stop_table_init(&f->stops, a));
    f->stops_made = true;
    size_t none = 0;
    TRY(pdf_take(w, PDF_FIRST_PAGE + pages * 3, &none));
    TRY(w->inks && w->inks->cmyk_profile ? pdf_take(w, 2, &f->profile_object) : LITRYN_OK);
    TRY(w->pdfx ? pdf_take(w, 1, &f->srgb_object) : LITRYN_OK);
    /* PDF/X-4 is based on PDF 1.6 (ISO 15930-7). */
    return literal(w, w->pdfx ? "%PDF-1.6\n%\342\343\317\323\n" : "%PDF-1.7\n%\342\343\317\323\n");
}

void litryn_text_svg_pdf_close_file(writer *w, hb_font_t **fonts)
{
    pdf_file *f = w->file;
    if (!f)
    {
        return;
    }
    pdf_streams_release(w);
    litryn_text_svg_pdf_fonts_release(w, fonts);
    litryn_vector *const lists[] = {
        &f->objects, &f->pack.values, &f->states, &f->xobjects, &f->shadings,    &f->text_shadings,
        &f->texts,   &f->text_bytes,  &f->images, &f->forms,    &f->items,       &f->links,
        &f->parents, &f->page_items,  &f->tags,   &f->pictures, &f->destinations};
    for (size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); ++i)
    {
        litryn_text_svg_pdf_list_release(w, lists[i]);
    }
    litryn_text_svg_pdf_table_release(w, &f->text_table);
    litryn_text_svg_pdf_table_release(w, &f->image_table);
    if (f->stops_made)
    {
        litryn_stop_table_destroy(&f->stops);
    }
    litryn_text_svg_pdf_array_release(w, f, 1, sizeof(*f), _Alignof(pdf_file));
    w->file = NULL;
}

/* What the font writer (text_svg_pdf_fonts.c) writes its objects with. */
litryn_result litryn_text_svg_pdf_object(writer *w, size_t id)
{
    return pdf_object(w, id);
}

litryn_result litryn_text_svg_pdf_take(writer *w, size_t count, size_t *first)
{
    return pdf_take(w, count, first);
}

litryn_result litryn_text_svg_pdf_reference(writer *w, size_t id)
{
    return pdf_reference(w, id);
}

litryn_result litryn_text_svg_pdf_generated(writer *w, const unsigned char *data, size_t count)
{
    return pdf_generated(w, 0, data, count);
}

litryn_result litryn_text_svg_pdf_body_begin(writer *w)
{
    return pdf_body_begin(w);
}

litryn_result litryn_text_svg_pdf_body_end(writer *w)
{
    return pdf_body_end(w, 0);
}

bool litryn_text_svg_pdf_scope_hidden(const writer *w, size_t scope)
{
    return pdf_scope_hidden(w, scope);
}

size_t litryn_text_svg_utf8_scalar(const unsigned char *bytes, size_t length, litryn_u32 *out)
{
    return utf8_codepoint(bytes, length, out);
}
