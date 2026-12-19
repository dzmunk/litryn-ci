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
    return w->profile_object ? "/DeviceCMYK" : "/DeviceRGB";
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
 * object stream where the last of them stood, numbered after every object the plan numbers, so
 * what is gathered stays bounded however long the document. Streams stay where they are written.
 * The cross-reference stream (7.5.8) after the last object finds each object, by its offset or by
 * its object stream and index there. */
enum
{
    PDF_PACK_OBJECTS = 128
};

typedef struct pdf_pack
{
    /* Per object number: its ordinal among the objects packed, plus one; zero for one written in
     * place, whose offset is in `offsets`. */
    size_t *member;
    size_t first;         /* The first object stream's number: one past the plan's objects. */
    size_t next;          /* The next object stream's (or, once packing ends, the xref stream's). */
    size_t open;          /* The object being written, zero for none. */
    bool open_stream;     /* It is a stream (pdf_stream_open). */
    bool packing;         /* Objects that are not streams are being packed. */
    litryn_vector values; /* The gathered values, back to back. */
    size_t ids[PDF_PACK_OBJECTS], ends[PDF_PACK_OBJECTS];
    size_t gathered; /* Values gathered: each one's object and where it ends in `values`. */
    size_t packed;   /* Objects packed so far. */
} pdf_pack;

static litryn_result pdf_body_begin(writer *w);
static litryn_result pdf_body_hold(writer *w);
static litryn_result pdf_generated(writer *w, size_t *offsets, size_t length_id,
                                   const unsigned char *data, size_t count);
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

static litryn_result pdf_object(writer *w, size_t *offsets, size_t id);

/* The values gathered, as one object stream: N pairs of object number and offset from /First,
 * then the values. */
static litryn_result pdf_pack_flush(writer *w, size_t *offsets)
{
    pdf_pack *k = w->pack;
    if (!k->gathered)
    {
        return LITRYN_OK;
    }
    size_t first = 0;
    for (size_t i = 0; i < k->gathered; ++i)
    {
        first += decimal_digits(k->ids[i]) + decimal_digits(i ? k->ends[i - 1] : 0) + 2;
    }
    TRY(pdf_object(w, offsets, k->next++));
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
    return pdf_generated(w, offsets, 0, w->body.data, w->body.length);
}

/* The object being written is complete: one that is not a stream, while packing, moves into the
 * object stream being gathered. */
static litryn_result pdf_pack_close(writer *w, size_t *offsets)
{
    pdf_pack *k = w->pack;
    const size_t id = k->open;
    k->open = 0;
    if (!id || !k->packing || k->open_stream)
    {
        return LITRYN_OK;
    }
    static const char end[] = "endobj\n";
    const size_t start = offsets[id] + decimal_digits(id) + sizeof(" 0 obj\n") - 1;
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
    w->bytes.length = offsets[id];
    offsets[id] = 0;
    k->member[id] = ++k->packed;
    k->ids[k->gathered] = id;
    k->ends[k->gathered++] = k->values.length;
    return k->gathered == PDF_PACK_OBJECTS ? pdf_pack_flush(w, offsets) : LITRYN_OK;
}

/* Packing ends: what is gathered is written, and every later object stays in place. */
static litryn_result pdf_pack_end(writer *w, size_t *offsets)
{
    TRY(pdf_pack_close(w, offsets));
    TRY(pdf_pack_flush(w, offsets));
    w->pack->packing = false;
    return LITRYN_OK;
}

/* The keyword that makes the object being written a stream, which stays in place. */
static litryn_result pdf_stream_open(writer *w, const char *keyword)
{
    w->pack->open_stream = true;
    return literal(w, keyword);
}

/* PDF 1.7 uses the native paint projection, not an SVG/HTML parser. Object
 * numbers and byte offsets are local to this export; no timestamps or source
 * strings enter the file. Forms share exact native face/glyph outlines. */
static litryn_result pdf_object(writer *w, size_t *offsets, size_t id)
{
    TRY(pdf_pack_close(w, offsets));
    offsets[id] = w->bytes.length;
    w->pack->open = id;
    w->pack->open_stream = false;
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

static litryn_result pdf_generated(writer *w, size_t *offsets, size_t length_id,
                                   const unsigned char *data, size_t count)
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

/* The cross-reference stream (ISO 32000-1 7.5.8), the last object, its dictionary the trailer: a
 * row per object number of a type byte, a field `width` bytes wide and a two-byte one, each
 * big-endian. Type 0 is object 0, the free list's head (next 0, generation 65535); type 1 an
 * object in place (its offset, generation 0); type 2 a packed one (its object stream, its index
 * there). Compressed, each row is PNG's Up of the row above (/Predictor 12), which leaves the
 * climbing offsets and indexes small differences; uncompressed, the rows as they are. `id` is
 * PDF/X-4's file identifier, NULL for none. */
static litryn_result pdf_xref_stream(writer *w, size_t *offsets, const unsigned char *id)
{
    const pdf_pack *k = w->pack;
    const size_t self = k->next;
    TRY(pdf_object(w, offsets, self));
    const size_t size = self + 1;
    size_t most = 0;
    for (size_t i = 1; i < size; ++i)
    {
        const size_t value =
            k->member[i] ? k->first + (k->member[i] - 1) / PDF_PACK_OBJECTS : offsets[i];
        if (!value)
        {
            return LITRYN_ERROR_LIMIT; /* Planned and never written. */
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
    if (w->info_object)
    {
        TRY(literal(w, "/Info "));
        TRY(pdf_reference(w, w->info_object));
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
    unsigned char row[3 + sizeof(size_t)], above[3 + sizeof(size_t)] = {0}, out[4 + sizeof(size_t)];
    for (size_t i = 0; i < size; ++i)
    {
        const size_t member = k->member[i];
        const size_t field = !i       ? 0
                             : member ? k->first + (member - 1) / PDF_PACK_OBJECTS
                                      : offsets[i];
        const size_t index = !i ? 0xffffu : member ? (member - 1) % PDF_PACK_OBJECTS : 0;
        row[0] = !i ? 0 : member ? 2 : 1;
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
        return pdf_generated(w, offsets, 0, w->body.data, w->body.length);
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
        TRY(pdf_stream_open(w, ">>\nstream\n"));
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
        TRY(pdf_stream_open(w, ">>\nstream\n"));
        const size_t start = w->bytes.length;
        TRY(litryn_text_svg_append(w, (const char *)im->encoded + im->colour.offset,
                                   im->colour.length));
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
        TRY(litryn_text_svg_append(w, (const char *)parts.bytes[k], take));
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

/* Graphic `index`'s shading, named by it. */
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
        w->lab = w->lab || litryn_text_display_rule_at(v, i).ink.space == LITRYN_INK_LAB;
        w->registration = w->registration ||
                          litryn_text_display_rule_at(v, i).ink.space == LITRYN_INK_REGISTRATION;
    }
    size_t page = 0;
    for (size_t i = 0; i < v->draw_count; ++i)
    {
        const litryn_text_display_page_records *r = litryn_text_display_seek(v, &page, i, 1);
        const litryn_text_draw d = litryn_text_display_page_draw(r, i - r->first_draw);
        const litryn_text_draw_style *st = &r->styles[d.style - r->first_style];
        /* The states its glyphs are shown in (litryn_text_svg_pdf_show): a stroked glyph is
         * filled and stroked at once, each ink overprinting as it says (/ovf, /ovs where they
         * differ); gradient text's stroke is a path of its own. */
        const bool fill = litryn_text_svg_text_overprints(st->color, &st->ink);
        const bool stroke =
            st->stroke_width && litryn_text_svg_text_overprints(st->stroke_color, &st->stroke_ink);
        const bool together = st->stroke_width && !st->gradient;
        w->overprints = w->overprints || (together ? fill && stroke : fill || stroke);
        w->overprint_fill = w->overprint_fill || (together && fill && !stroke);
        w->overprint_stroke = w->overprint_stroke || (together && stroke && !fill);
        w->lab = w->lab || st->ink.space == LITRYN_INK_LAB;
        w->registration = w->registration || st->ink.space == LITRYN_INK_REGISTRATION;
        if (st->stroke_width)
        {
            w->lab = w->lab || st->stroke_ink.space == LITRYN_INK_LAB;
            w->registration = w->registration || st->stroke_ink.space == LITRYN_INK_REGISTRATION;
        }
        if (st->gradient)
        {
            /* Each shade its text fills with, named by first use before the pages name it. */
            size_t k = 0;
            TRY(litryn_text_svg_text_shade_find(w, v, st->gradient, d.geometry.line, &k));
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
        if (litryn_text_display_rule_at(v, i).gradient)
        {
            /* A text line's shade, after every glyph's. */
            size_t k = 0;
            TRY(litryn_text_svg_text_shade_find(w, v, litryn_text_display_rule_at(v, i).gradient,
                                                litryn_text_display_rule_at(v, i).line, &k));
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
    if (g->page_picture && !w->mask_depth && !pdf_scope_hidden(w, w->scope_parent[index]))
    {
        const litryn_text_svg_structure *q = w->structure;
        if (!q || g->page_picture > q->page_pictures || q->page_pictures > q->tag_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        figure_tag = q->tag_count - q->page_pictures + (g->page_picture - 1);
        const litryn_text_svg_tag *tag = &q->tags[figure_tag];
        if (!tag->page_box || tag->line != g->page || tag->role != LITRYN_TEXT_SVG_ROLE_FIGURE)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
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
        TRY(litryn_text_svg_pdf_numbers(w, clip, 4));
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
        TRY(litryn_text_svg_pdf_numbers(w, matrix, 6));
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
size_t litryn_text_svg_page_masks(const litryn_text_svg_graphic *graphics, size_t count)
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
    const size_t most = litryn_text_svg_page_masks(graphics, count);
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

bool litryn_text_svg_pdf_cluster_key(const writer *w, const litryn_text_display_view *v,
                                     size_t page, size_t line, litryn_u32 cluster, pdf_key *key,
                                     size_t *logical)
{
    if (cluster == UINT32_MAX || !w->text_codes || w->text_codes[cluster] == UINT32_MAX)
    {
        return false;
    }
    const litryn_text_display_cluster c = cluster_on(v, page, cluster);
    /* A repeated line is generated: no link is made of it, and its maths, read the same, is in
     * no element. */
    const size_t display = w->order[line].repeated ? SIZE_MAX : w->order[line].display;
    key->link = pdf_link_at(w, display, c.logical_start);
    key->formula = pdf_formula_at(w, w->order[line].display, c.logical_start);
    key->span = pdf_span_at(w, display, c.logical_start);
    *logical = c.logical_start;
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
        *item = w->item_count;
        TRY(pdf_mark_content(w, tag, logical));
    }
    return LITRYN_OK;
}

/* A text string as a marked-content property: UTF-16BE with its mark, in hex. */
litryn_result litryn_text_svg_pdf_text_string(writer *w, const unsigned char *text, size_t length)
{
    return pdf_text_string(w, text, length);
}

/* The sequences page p's lines open (litryn_text_svg_pdf_line_order), as the page writes them. */
static litryn_result pdf_page_sequences(writer *w, const litryn_text_display_view *v, size_t p,
                                        size_t *count)
{
    const size_t end = litryn_text_display_page_at(v, p).first_glyph +
                       litryn_text_display_page_at(v, p).glyph_count;
    for (size_t i = litryn_text_display_page_at(v, p).first_glyph; i < end;)
    {
        const size_t line = draw_on(v, p, i).geometry.line;
        size_t last = i + 1;
        while (last < end && draw_on(v, p, last).geometry.line == line)
        {
            ++last;
        }
        TRY(litryn_text_svg_pdf_line_order(w, v, p, i, last, w->line_order));
        for (size_t r = 0; r < w->line_order->run_count; ++r)
        {
            *count += w->line_order->runs[r].reads;
        }
        i = last;
    }
    return LITRYN_OK;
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
    if (v->cluster_count > SIZE_MAX / 8 / sizeof(size_t) || v->cluster_count >= UINT32_MAX)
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
    /* Each cluster's text, kept in its entry until the entries are interned below. */
    size_t cluster_page = 0;
    for (size_t i = 0; i < v->cluster_count; ++i)
    {
        const litryn_text_display_page_records *records =
            litryn_text_display_seek(v, &cluster_page, i, 0);
        const litryn_text_display_cluster c =
            litryn_text_display_page_cluster(records, i - records->first_cluster);
        w->text_codes[i] = (litryn_u32)i;
        w->text_entries[i] = (pdf_text_entry){NULL, 0};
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
        w->text_entries[i] = (pdf_text_entry){inserted ? incidental : text,
                                              inserted ? sizeof(incidental) : c.text_length};
        /* A mark or a format character (a soft hyphen, a joiner) set with no width of its own
         * has no box a reader could find a word's letters in: it reads with the cluster on its
         * line whose text it continues, which reads as both. */
        litryn_u32 first = 0;
        (void)litryn_text_svg_utf8_scalar(text, c.text_length, &first);
        const hb_unicode_general_category_t category =
            hb_unicode_general_category(hb_unicode_funcs_get_default(), first);
        if (c.geometry.inline_start != c.geometry.inline_end || inserted ||
            (category != HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK &&
             category != HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK &&
             category != HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK &&
             category != HB_UNICODE_GENERAL_CATEGORY_FORMAT))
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
            size_t page = cluster_page;
            const litryn_text_display_page_records *at = litryn_text_display_seek(v, &page, j, 0);
            const litryn_text_display_cluster other =
                litryn_text_display_page_cluster(at, j - at->first_cluster);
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
        if (root != i && w->text_codes[root] == root && w->text_entries[root].text)
        {
            pdf_text_entry *e = &w->text_entries[root];
            const unsigned char *end = w->text_entries[i].text + w->text_entries[i].length;
            e->length = end > e->text + e->length ? (size_t)(end - e->text) : e->length;
        }
    }
    /* One entry per distinct text, in cluster order. */
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < v->cluster_count; ++i)
    {
        const bool reads = w->text_codes[i] == i && w->text_entries[i].text;
        w->text_codes[i] = UINT32_MAX;
        if (!reads)
        {
            continue;
        }
        const unsigned char *text = w->text_entries[i].text;
        const size_t text_length = w->text_entries[i].length;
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
            w->text_entries[w->text_entry_count++] = (pdf_text_entry){text, text_length};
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
            else if (g->page_picture)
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
            const litryn_glyph_geometry_page held = litryn_text_display_page_at(v, p),
                                             *page = &held;
            for (size_t i = page->first_line; i < page->first_line + page->line_count; ++i)
            {
                const size_t line = w->page_lines[i];
                if (pdf_scope_hidden(w, w->line_scope[line]))
                {
                    continue;
                }
                const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
                size_t current = SIZE_MAX;
                for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
                {
                    const litryn_text_display_cluster cluster_value = cluster_on(v, l.page, c);
                    const litryn_text_display_cluster *cluster = &cluster_value;
                    if (w->text_codes[c] == UINT32_MAX)
                    {
                        continue;
                    }
                    const size_t link =
                        w->order[line].repeated
                            ? SIZE_MAX
                            : pdf_link_at(w, w->order[line].display, cluster->logical_start);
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
                            f.turned = l.turned && litryn_text_display_cluster_turn(
                                                       litryn_text_display_records_at(v, l.page),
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
            for (size_t p = 0; p < v->page_count; ++p)
            {
                TRY(pdf_page_sequences(w, v, p, &sequences));
            }
            w->fragment_count = count;
            TRY(pdf_plan_array(w, 6, count, sizeof(pdf_fragment), _Alignof(pdf_fragment),
                               (void **)&w->fragments));
            TRY(pdf_plan_array(w, 7, v->page_count + 1, sizeof(size_t), _Alignof(size_t),
                               (void **)&w->page_fragments));
            for (size_t g = 0; g < w->graphic_count; ++g)
            {
                sequences += w->graphics[g].op == LITRYN_TEXT_SVG_PAINT &&
                             (w->graphics[g].figure || w->graphics[g].page_picture);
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
    litryn_text_svg_pdf_fonts_release(w);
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
                if (tag->page_box)
                {
                    /* The page image already carries its world transform. */
                    const litryn_page_box *page = &v->page_boxes[tag->line];
                    at[0] = corners[k][0] * 72;
                    at[1] = ((double)page->paper_height / 4294967296.0 - corners[k][1]) * 72;
                }
                else
                {
                    pdf_user_point(w, v, tag->line, corners[k][0], corners[k][1], at);
                }
                box[0] = !k || at[0] < box[0] ? at[0] : box[0];
                box[1] = !k || at[1] < box[1] ? at[1] : box[1];
                box[2] = !k || at[0] > box[2] ? at[0] : box[2];
                box[3] = !k || at[1] > box[3] ? at[1] : box[3];
            }
            TRY(literal(w, "/A << /O /Layout /BBox ["));
            TRY(litryn_text_svg_pdf_numbers(w, box, 4));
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
            const pdf_item *item = w->kids[k].kind == 0 ? &w->items[w->kids[k].index] : NULL;
            page = item && item->form == SIZE_MAX ? item->page : SIZE_MAX;
        }
        if (page != SIZE_MAX)
        {
            TRY(literal(w, "/Pg "));
            TRY(pdf_reference(w, w->page_object_base + page * 3));
        }
        TRY(literal(w, "/K [ "));
        for (size_t k = 0; k < kids; ++k)
        {
            const pdf_kid *kid = &w->kids[k];
            const pdf_item *item = kid->kind == 0 ? &w->items[kid->index] : NULL;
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
                const pdf_fragment *f = &w->fragments[kid->index];
                TRY(literal(w, "<< /Type /OBJR /Pg "));
                TRY(pdf_reference(w, w->page_object_base +
                                         litryn_text_display_line_page(v, f->line) * 3));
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
            const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, d->line);
            pdf_user_point(w, v, d->line, (double)line.inline_origin / 4294967296.0,
                           (double)line.block_start / 4294967296.0, at);
            page = line.page;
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
        TRY(litryn_text_svg_pdf_numbers(w, at, 2));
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
        const litryn_glyph_geometry_line line = litryn_text_display_line_at(v, m->line);
        double at[2];
        pdf_user_point(w, v, m->line, (double)line.inline_origin / 4294967296.0,
                       (double)line.block_start / 4294967296.0, at);
        TRY(literal(w, "/Dest ["));
        TRY(pdf_reference(w, w->page_object_base + line.page * 3));
        TRY(literal(w, " /XYZ "));
        TRY(litryn_text_svg_pdf_numbers(w, at, 2));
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
    const litryn_glyph_geometry_line l = litryn_text_display_line_at(v, line);
    bool first = true;
    litryn_glyph_turn a;
    int64_t origin[2] = {0, 0};
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = cluster_on(v, l.page, c);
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
    for (size_t c = l.first_cluster; c < l.first_cluster + l.cluster_count; ++c)
    {
        const litryn_text_display_cluster cluster = cluster_on(v, l.page, c);
        const litryn_layout_unit a = cluster.geometry.inline_start, b = cluster.geometry.inline_end;
        const litryn_layout_unit left = a < b ? a : b, right = a < b ? b : a;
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    const size_t start = w->bytes.length;
    TRY(litryn_text_svg_append(w, (const char *)p->content, p->content_length));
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
static litryn_result pdf_metadata(writer *w, size_t *offsets, const unsigned char digest[32])
{
    const litryn_text_svg_pdfx *x = w->pdfx;
    TRY(pdf_object(w, offsets, w->metadata_object));
    TRY(literal(w, "<< /Type /Metadata /Subtype /XML /Length "));
    TRY(pdf_reference(w, w->metadata_object + 1));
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
    size_t start = w->bytes.length;
    TRY(litryn_text_svg_append(w, paint, sizeof(paint)));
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
    TRY(pdf_stream_open(w, ">>\nstream\n"));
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

/* The transparency groups' and masks' forms, each with its box (litryn_text_svg_scope_regions). */
static litryn_result pdf_form_objects(writer *w, const litryn_text_display_view *v, size_t *offsets)
{
    if (!w->form_count)
    {
        return LITRYN_OK;
    }
    const size_t most = litryn_text_svg_page_masks(w->graphics, w->graphic_count);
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
    r = r == LITRYN_OK
            ? litryn_text_svg_scope_regions(w, v, 0, w->graphic_count, masks, boxes, w->form_count)
            : r;
    r = r == LITRYN_OK ? pdf_form_write(w, v, offsets, boxes) : r;
    if (masks)
    {
        litryn_deallocate(allocator, masks, most * sizeof(size_t), _Alignof(size_t));
    }
    litryn_deallocate(allocator, boxes, w->form_count * 4 * sizeof(double), _Alignof(double));
    return r;
}

/* Line draws [first, end) of page p, run by run in the order litryn_text_svg_pdf_line_order
 * gives, each run in its marked-content sequence. */
static litryn_result pdf_line_show(writer *w, const litryn_text_display_view *v, size_t p,
                                   size_t first, size_t end, hb_font_t **fonts,
                                   hb_draw_funcs_t *draw)
{
    const pdf_line_order *o = w->line_order;
    TRY(litryn_text_svg_pdf_line_order(w, v, p, first, end, w->line_order));
    const size_t line = draw_on(v, p, first).geometry.line;
    pdf_show show = {.block = SIZE_MAX};
    for (size_t r = 0; r < o->run_count; ++r)
    {
        const pdf_run *run = &o->runs[r];
        size_t item = SIZE_MAX;
        TRY(run->reads ? pdf_sequence_open(w, line, &run->key, run->logical, &item)
                       : literal(w, "/Artifact BMC\n"));
        if (item != SIZE_MAX && run->least < w->items[item].key)
        {
            w->items[item].key = run->least; /* A right-to-left run reads from its far end. */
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
            TRY(litryn_text_svg_pdf_show(w, &show, v, p, o->order[k], fonts, draw));
        }
        TRY(litryn_text_svg_pdf_show_end(w, &show));
        TRY(literal(w, "EMC\n"));
    }
    w->work.glyphs += end - first;
    return LITRYN_OK;
}

static litryn_result pdf_content(writer *w, const litryn_text_display_view *v, hb_font_t **fonts,
                                 hb_draw_funcs_t *draw, const litryn_text_svg_page_extent *bleed,
                                 size_t *offsets)
{
    const size_t image_base = 4;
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
    if (w->form_count || w->overprints || w->overprint_fill || w->overprint_stroke)
    {
        /* Overprinting paint's state (LANGUAGE §5), the fill's or the stroke's alone for stroked
         * text whose inks differ, then groups' opacity and masks. */
        TRY(literal(w, "/ExtGState << "));
        TRY(literal(w,
                    w->overprints ? "/ov << /Type /ExtGState /OP true /op true /OPM 1 >> " : ""));
        TRY(literal(w, w->overprint_fill ? "/ovf << /Type /ExtGState /OP false /op true /OPM 1 >> "
                                         : ""));
        TRY(literal(w, w->overprint_stroke
                           ? "/ovs << /Type /ExtGState /OP true /op false /OPM 1 >> "
                           : ""));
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
    TRY(litryn_text_svg_pdf_font_resources(w));
    TRY(literal(w, ">>\nendobj\n"));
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
            TRY(pdf_stream_open(w, ">>\nstream\n"));
            const size_t start = w->bytes.length;
            TRY(litryn_text_svg_append(w, (const char *)im->encoded, im->bytes));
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
        TRY(pdf_stream_open(w, ">>\nstream\n"));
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
        TRY(litryn_text_svg_pdf_color(w, 0, &litryn_text_svg_black_ink, false));
        w->mask_ordinal = 0;
        w->page_mcid = 0;
        w->current_page = p;
        w->page_items[p] = w->item_count;
        /* The page's units in the order text is written (OUTPUT "PDF text order"): each line's
         * glyphs shown in its fonts (OUTPUT "PDF fonts"), in the marked content its text reads in
         * (OUTPUT "Tagged PDF profile"), then its rules. */
        size_t units = 0;
        TRY(litryn_text_svg_pdf_page_order(w, v, p, next_graphic, next_rule, w->line_rank, w->units,
                                           &units));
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
                TRY(pdf_line_show(w, v, p, unit->index, unit->end, fonts, draw));
            }
            if (unit->rule_end > unit->rule_first)
            {
                size_t rule = unit->rule_first;
                TRY(literal(w, "/Artifact BMC\n"));
                TRY(litryn_text_svg_rules_through(w, v, fonts, p,
                                                  unit->kind == PDF_UNIT_LINE
                                                      ? draw_on(v, p, unit->index).geometry.line
                                                      : SIZE_MAX,
                                                  &rule));
                TRY(literal(w, "EMC\n"));
            }
        }
        while (next_graphic < w->graphic_count && w->graphics[next_graphic].page == p)
        {
            ++next_graphic;
        }
        while (next_rule < v->rule_count && litryn_text_display_rule_at(v, next_rule).page == p)
        {
            ++next_rule;
        }
        TRY(literal(w, "Q\n"));
        TRY(pdf_body_end(w, offsets, id + 2));
    }
    TRY(pdf_form_objects(w, v, offsets));
    TRY(litryn_text_svg_pdf_font_objects(w, offsets));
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
    /* Every object so far is written; what X-4 writes after them, and the cross-reference stream,
     * stay in place. */
    TRY(pdf_pack_end(w, offsets));
    unsigned char file_id[16];
    if (w->pdfx)
    {
        TRY(pdf_x4_objects(w, offsets, file_id));
    }
    const size_t xref = w->bytes.length;
    TRY(pdf_xref_stream(w, offsets, w->pdfx ? file_id : NULL));
    TRY(literal(w, "startxref\n"));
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
                                      hb_font_t **fonts, hb_draw_funcs_t *draw,
                                      const litryn_text_svg_page_extent *bleed);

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
    litryn_result planned = litryn_text_svg_pdf_image_index(w);
    planned = planned == LITRYN_OK ? pdf_placed_read(w) : planned;
    if (planned == LITRYN_OK)
    {
        planned = emit_pdf_planned(w, v, fonts, draw, bleed);
    }
    pdf_placed_release(w);
    litryn_text_svg_pdf_image_index_release(w);
    return planned;
}

static litryn_result emit_pdf_planned(writer *w, const litryn_text_display_view *v,
                                      hb_font_t **fonts, hb_draw_funcs_t *draw,
                                      const litryn_text_svg_page_extent *bleed)
{
    if (w->graphic_count > (SIZE_MAX - 4 - v->page_count * 3) / 4)
    {
        return LITRYN_ERROR_LIMIT;
    }
    w->form_count = litryn_text_svg_scope_forms(w->graphics, w->graphic_count);
    TRY(pdf_text_index(w, v));
    const size_t painted = 3 + w->graphic_count * 4 + v->page_count * 3 + w->form_count * 2;
    TRY(pdf_plan(w, v));
    TRY(litryn_text_svg_pdf_fonts_plan(w, v, fonts));
    TRY(litryn_text_svg_pdf_order_plan(w, v));
    TRY(pdf_plan_links(w, v));
    w->font_object_base = painted + 1;
    const size_t text_objects = painted + litryn_text_svg_pdf_font_objects_count(w);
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
    /* Every number the file may use: object 0, the plan's objects, the object streams they could
     * fill and the cross-reference stream. Each has its offset and its place in an object stream.
     */
    if (objects > SIZE_MAX / 2 - 3)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t numbers = objects + 2 + (objects + PDF_PACK_OBJECTS - 1) / PDF_PACK_OBJECTS;
    const size_t room = w->limits.storage_bytes > w->temporary_bytes
                            ? w->limits.storage_bytes - w->temporary_bytes
                            : 0;
    if (numbers > room / sizeof(size_t) / 2 ||
        w->form_count > (room - numbers * 2 * sizeof(size_t)) / sizeof(litryn_vector))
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
    const size_t bytes = numbers * 2 * sizeof(size_t);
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
    pdf_pack pack = {
        .member = offsets + numbers, .first = objects + 1, .next = objects + 1, .packing = true};
    litryn_result result = litryn_vector_init(&pack.values, w->bytes.allocator, 1, 1);
    w->pack = &pack;
    result = result == LITRYN_OK ? pdf_content(w, v, fonts, draw, bleed, offsets) : result;
    w->temporary_bytes -= pack.values.capacity;
    litryn_vector_destroy(&pack.values);
    w->pack = NULL;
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

litryn_result litryn_text_svg_emit_pdf(writer *w, const litryn_text_display_view *v,
                                       hb_font_t **fonts, hb_draw_funcs_t *draw, entry *entries,
                                       size_t slots, const litryn_text_svg_page_extent *bleed)
{
    litryn_result result = litryn_vector_init(&w->body, w->bytes.allocator, 1, 1);
    result =
        result == LITRYN_OK ? litryn_vector_init(&w->deflated, w->bytes.allocator, 1, 1) : result;
    result = result == LITRYN_OK ? emit_pdf_body(w, v, fonts, draw, entries, slots, bleed) : result;
    pdf_streams_release(w);
    pdf_text_release(w);
    return result;
}

/* What the font writer (text_svg_pdf_fonts.c) writes its objects with. */
litryn_result litryn_text_svg_pdf_object(writer *w, size_t *offsets, size_t id)
{
    return pdf_object(w, offsets, id);
}

litryn_result litryn_text_svg_pdf_reference(writer *w, size_t id)
{
    return pdf_reference(w, id);
}

litryn_result litryn_text_svg_pdf_generated(writer *w, const unsigned char *data, size_t count)
{
    return pdf_generated(w, NULL, 0, data, count);
}

litryn_result litryn_text_svg_pdf_body_begin(writer *w)
{
    return pdf_body_begin(w);
}

litryn_result litryn_text_svg_pdf_body_end(writer *w, size_t *offsets)
{
    return pdf_body_end(w, offsets, 0);
}

bool litryn_text_svg_pdf_scope_hidden(const writer *w, size_t scope)
{
    return pdf_scope_hidden(w, scope);
}

size_t litryn_text_svg_utf8_scalar(const unsigned char *bytes, size_t length, litryn_u32 *out)
{
    return utf8_codepoint(bytes, length, out);
}
