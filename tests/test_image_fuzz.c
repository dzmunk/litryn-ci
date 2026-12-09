/* Structure-aware mutation of every image reader, for the sanitizer lane (label fuzz): the JPEG
 * decoder and header reader, the PNG profile, header reader and provider (libpng behind its
 * preflight), the TIFF header reader and decoder, the placed-PDF reader and the SVG reader. Each
 * mutant is a heap copy of exactly its bytes, so a read past them is the sanitizer's, read on an
 * allocator that tracks every block and refuses past a cap, so a mutant claiming a huge picture
 * fails an allocation cleanly instead of reaching the system's. Mutations keep the formats' framing
 * where blind ones would stop at the first check: PNG chunks get their CRCs made again, JPEG
 * segments keep their lengths, TIFF edits change one IFD0 entry or the bytes it names, and PDF
 * edits keep every byte offset. Besides "no crash, no leak, a result it documents", the readers are
 * held to each other: what the provider admits the graph's profile and header readers admit at the
 * same size, a refusal the profile gives is the provider's, and a JPEG the header refuses the
 * decoder refuses for the same reason; a TIFF decodes only when its header admits it.
 * LITRYN_FUZZ_ROUNDS scales the rounds (default 1). */
#include "jpeg.h"
#include "jpeg_fixtures.h"
#include "pdf.h"
#include "pdf_fixtures.h"
#include "png_header.h"
#include "png_seeds.h"
#include "raster_image.h"
#include "svg.h"
#include "svg_fixtures.h"
#include "test.h"
#include "tiff.h"
#include "tiff_fixtures.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum
{
    MUTANT_BYTES = 1 << 17,
    /* The most a mutant may hold at once: a decoded picture past it refuses as an allocation. */
    CAP = 64 << 20
};

/* An allocator over the test allocator that refuses a block past CAP of live bytes. */
typedef struct capped
{
    test_allocator_state state;
    litryn_allocator inner;
    size_t live;
} capped;

static void *capped_allocate(void *user, size_t size, size_t alignment)
{
    capped *c = user;
    if (size > CAP - c->live)
    {
        return NULL;
    }
    void *memory = c->inner.allocate(c->inner.user, size, alignment);
    c->live += memory ? size : 0;
    return memory;
}

static void capped_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    capped *c = user;
    c->live -= size;
    c->inner.deallocate(c->inner.user, memory, size, alignment);
}

static capped *capped_make(void)
{
    static capped c;
    memset(&c, 0, sizeof(c));
    c.inner = test_allocator_make(&c.state);
    return &c;
}

static litryn_allocator capped_allocator(capped *c)
{
    return (litryn_allocator){c, capped_allocate, capped_deallocate};
}

static uint64_t rng = UINT64_C(0x9e3779b97f4a7c15);

static uint64_t next(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static size_t below(size_t n)
{
    return n ? (size_t)(next() % n) : 0;
}

typedef struct mutant
{
    unsigned char bytes[MUTANT_BYTES];
    size_t size;
} mutant;

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(unsigned char *p, uint32_t n)
{
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static uint32_t crc(const unsigned char *p, size_t n)
{
    uint32_t value = 0xffffffffu;
    for (size_t i = 0; i < n; ++i)
    {
        value ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
        {
            value = (value >> 1) ^ ((value & 1u) ? 0xedb88320u : 0);
        }
    }
    return ~value;
}

/* Blind edits: flipped bits, random bytes, a range removed, duplicated or cut off. */
static void blind(mutant *m)
{
    if (!m->size)
    {
        return;
    }
    switch (below(5))
    {
        case 0:
            m->bytes[below(m->size)] ^= (unsigned char)(1u << below(8));
            break;
        case 1:
            m->bytes[below(m->size)] = (unsigned char)next();
            break;
        case 2:
        {
            const size_t at = below(m->size);
            const size_t n = 1 + below(m->size - at < 64 ? m->size - at : 64);
            memmove(m->bytes + at, m->bytes + at + n, m->size - at - n);
            m->size -= n;
            break;
        }
        case 3:
        {
            const size_t at = below(m->size);
            const size_t n = 1 + below(m->size - at < 64 ? m->size - at : 64);
            if (m->size + n <= MUTANT_BYTES)
            {
                memmove(m->bytes + at + n, m->bytes + at, m->size - at);
                m->size += n;
            }
            break;
        }
        default:
            m->size = below(m->size);
            break;
    }
}

/* A PNG's chunks, located: at most 64 (the seeds have few). */
typedef struct chunks
{
    size_t at[64];
    size_t count;
} chunks;

static bool chunks_of(const mutant *m, chunks *out)
{
    out->count = 0;
    for (size_t at = 8; at + 12 <= m->size && out->count < 64;)
    {
        const uint32_t length = be32(m->bytes + at);
        if (length > m->size - at - 12)
        {
            return false;
        }
        out->at[out->count++] = at;
        at += 12 + (size_t)length;
    }
    return out->count > 0;
}

static void recrc(mutant *m, size_t at)
{
    const uint32_t length = be32(m->bytes + at);
    put32(m->bytes + at + 8 + length, crc(m->bytes + at + 4, (size_t)length + 4));
}

static void insert_chunk(mutant *m, size_t at, const char *type, const unsigned char *data,
                         uint32_t length)
{
    if (m->size + 12 + length > MUTANT_BYTES)
    {
        return;
    }
    memmove(m->bytes + at + 12 + length, m->bytes + at, m->size - at);
    put32(m->bytes + at, length);
    memcpy(m->bytes + at + 4, type, 4);
    if (length)
    {
        memcpy(m->bytes + at + 8, data, length);
    }
    m->size += 12 + (size_t)length;
    recrc(m, at);
}

/* Framed PNG edits: IHDR's fields, a payload byte, an ancillary chunk added, a chunk dropped,
 * duplicated or moved, each with its CRC made again, so the reader past the CRC is reached. */
static void png_edit(mutant *m)
{
    chunks c;
    if (!chunks_of(m, &c) || below(8) == 0)
    {
        blind(m);
        return;
    }
    const size_t pick = c.at[below(c.count)];
    const uint32_t length = be32(m->bytes + pick);
    switch (below(6))
    {
        case 0:
        {
            /* IHDR: depth, colour type, interlace, a small size; the rest of the file unchanged. */
            static const unsigned char depths[] = {1, 2, 4, 8, 16, 3};
            static const unsigned char colours[] = {0, 2, 3, 4, 6, 5};
            unsigned char *ihdr = m->bytes + 16;
            const unsigned field = (unsigned)below(4);
            if (field == 0)
            {
                ihdr[8] = depths[below(sizeof(depths))];
            }
            else if (field == 1)
            {
                ihdr[9] = colours[below(sizeof(colours))];
            }
            else if (field == 2)
            {
                ihdr[12] = (unsigned char)below(3);
            }
            else
            {
                put32(ihdr + 4 * below(2), (uint32_t)(1 + below(300)));
            }
            recrc(m, 8);
            break;
        }
        case 1:
            if (length)
            {
                m->bytes[pick + 8 + below(length)] ^= (unsigned char)(1u << below(8));
                recrc(m, pick);
            }
            break;
        case 2:
        {
            static const char *const types[] = {"tEXt", "gAMA", "cHRM", "iCCP", "eXIf", "sRGB",
                                                "pHYs", "tRNS", "PLTE", "acTL", "cICP", "bKGD",
                                                "tIME", "sBIT", "zTXt", "iTXt", "QQQQ"};
            unsigned char data[40];
            const uint32_t n = (uint32_t)below(sizeof(data));
            for (uint32_t i = 0; i < n; ++i)
            {
                data[i] = (unsigned char)next();
            }
            insert_chunk(m, c.at[below(c.count)], types[below(sizeof(types) / sizeof(types[0]))],
                         data, n);
            break;
        }
        case 3:
            if (pick != 8)
            {
                memmove(m->bytes + pick, m->bytes + pick + 12 + length,
                        m->size - pick - 12 - length);
                m->size -= 12 + (size_t)length;
            }
            break;
        case 4:
            if (m->size + 12 + length <= MUTANT_BYTES)
            {
                memmove(m->bytes + pick + 12 + length, m->bytes + pick, m->size - pick);
                m->size += 12 + (size_t)length;
            }
            break;
        default:
            put32(m->bytes + pick, length + (uint32_t)below(3) - 1u);
            break;
    }
}

/* Framed JPEG edits: a byte inside one segment's payload (its length kept), a segment's length,
 * or a byte of the entropy data after the last scan's header. */
static void jpeg_edit(mutant *m)
{
    size_t starts[128];
    size_t count = 0;
    for (size_t at = 2; at + 4 <= m->size && count < 128;)
    {
        if (m->bytes[at] != 0xFF || m->bytes[at + 1] == 0xDA)
        {
            break;
        }
        const size_t length = ((size_t)m->bytes[at + 2] << 8) | m->bytes[at + 3];
        starts[count++] = at;
        at += 2 + length;
    }
    if (!count || below(6) == 0)
    {
        blind(m);
        return;
    }
    const size_t at = starts[below(count)];
    const size_t length = ((size_t)m->bytes[at + 2] << 8) | m->bytes[at + 3];
    switch (below(3))
    {
        case 0:
            if (length > 2 && at + 2 + length <= m->size)
            {
                m->bytes[at + 4 + below(length - 2)] = (unsigned char)next();
            }
            break;
        case 1:
            m->bytes[at + 2 + below(2)] ^= (unsigned char)(1u << below(8));
            break;
        default:
        {
            const size_t scan =
                starts[count - 1] + 2 +
                (((size_t)m->bytes[starts[count - 1] + 2] << 8) | m->bytes[starts[count - 1] + 3]);
            if (scan < m->size)
            {
                m->bytes[scan + below(m->size - scan)] ^= (unsigned char)(1u << below(8));
            }
            break;
        }
    }
}

/* PDF edits that keep every offset: a digit for a digit, a delimiter for a delimiter, a byte of a
 * stream; or a blind one. */
static void pdf_edit(mutant *m)
{
    if (below(4) == 0 || !m->size)
    {
        blind(m);
        return;
    }
    for (unsigned tries = 0; tries < 64; ++tries)
    {
        const size_t at = below(m->size);
        const unsigned char b = m->bytes[at];
        if (b >= '0' && b <= '9')
        {
            m->bytes[at] = (unsigned char)('0' + below(10));
            return;
        }
        static const char delimiters[] = "<>[]()/ ";
        if (strchr(delimiters, b) && b)
        {
            m->bytes[at] = (unsigned char)delimiters[below(sizeof(delimiters) - 1)];
            return;
        }
    }
    m->bytes[below(m->size)] ^= (unsigned char)(1u << below(8));
}

/* SVG edits: a number's digit, a quote or bracket, an element line repeated; or a blind one. */
static void svg_edit(mutant *m)
{
    if (below(3) == 0 || !m->size)
    {
        blind(m);
        return;
    }
    const size_t at = below(m->size);
    const unsigned char b = m->bytes[at];
    if (b >= '0' && b <= '9')
    {
        static const char digits[] = "0123456789.-e";
        m->bytes[at] = (unsigned char)digits[below(sizeof(digits) - 1)];
        return;
    }
    static const char marks[] = "<>\"'=/ ";
    m->bytes[at] = (unsigned char)marks[below(sizeof(marks) - 1)];
}

/* A heap copy of exactly the mutant's bytes on the capped allocator. */
static unsigned char *exact(litryn_allocator a, const mutant *m)
{
    unsigned char *bytes = NULL;
    CHECK(litryn_allocate(a, m->size ? m->size : 1, 1, (void **)&bytes) == LITRYN_OK);
    memcpy(bytes, m->bytes, m->size);
    return bytes;
}

static bool documented(litryn_result r)
{
    return r == LITRYN_OK || r == LITRYN_ERROR_INVALID_ARGUMENT || r == LITRYN_ERROR_LIMIT ||
           r == LITRYN_ERROR_OUT_OF_MEMORY;
}

static void settled(capped *c)
{
    CHECK(c->live == 0 && c->state.live_count == 0);
}

static size_t admitted[5];
static size_t refused[5];
/* Refusals past the first reader: the decoder's after the header admitted, the provider's after
 * the profile admitted. Both must occur, or the edits never reach the pixels. */
static size_t deeper[3];

static void jpeg_case(const mutant *m)
{
    capped *c = capped_make();
    const litryn_allocator a = capped_allocator(c);
    unsigned char *bytes = exact(a, m);
    litryn_jpeg_header header;
    const litryn_result read = litryn_jpeg_header_read(bytes, m->size, &header);
    CHECK(read == LITRYN_OK || read == LITRYN_ERROR_INVALID_ARGUMENT);
    const litryn_jpeg_refusal headed = header.refusal;
    const uint32_t width = header.width, height = header.height;
    /* EXIF's and XMP's readers over the whole mutant, as a structure of their own. */
    litryn_image_resolution resolution;
    CHECK(litryn_exif_orientation(bytes, m->size) <= 8);
    if (litryn_exif_resolution(bytes, m->size, &resolution) ||
        litryn_xmp_resolution(bytes, m->size, &resolution))
    {
        CHECK(resolution.unit && resolution.x[0] && resolution.x[1] && resolution.y[0] &&
              resolution.y[1]);
    }
    /* Colours as the graph reads them: read alike whenever the header admits the bytes. */
    litryn_image_colour colour;
    litryn_image_colour_refusal tinted = LITRYN_IMAGE_COLOUR_ADMITTED;
    const litryn_result coloured = litryn_image_colour_read(a, bytes, m->size, &colour, &tinted);
    CHECK(documented(coloured));
    CHECK(read != LITRYN_OK || coloured == LITRYN_OK);
    CHECK(coloured != LITRYN_OK ||
          (colour.orientation >= 1 && colour.orientation <= 8 &&
           colour.components == header.components &&
           (colour.space == LITRYN_IMAGE_DEVICE || colour.space == LITRYN_IMAGE_ICC)));
    litryn_jpeg_header decoded;
    unsigned char *rgba = NULL;
    size_t peak = 0;
    const litryn_result r = litryn_jpeg_decode(a, bytes, m->size, CAP, &decoded, &rgba, &peak);
    CHECK(documented(r));
    if (r == LITRYN_OK)
    {
        CHECK(rgba && decoded.refusal == LITRYN_JPEG_ADMITTED && read == LITRYN_OK);
        CHECK(decoded.width == width && decoded.height == height);
        litryn_deallocate(a, rgba, (size_t)decoded.width * decoded.height * 4,
                          _Alignof(max_align_t));
        ++admitted[0];
    }
    else
    {
        CHECK(!rgba &&
              (r == LITRYN_ERROR_OUT_OF_MEMORY || decoded.refusal != LITRYN_JPEG_ADMITTED));
        /* What the header refuses the decoder refuses, for the same reason. */
        CHECK(read == LITRYN_OK || decoded.refusal == headed);
        deeper[0] += read == LITRYN_OK;
        ++refused[0];
    }
    litryn_deallocate(a, bytes, m->size ? m->size : 1, 1);
    settled(c);
}

/* A PNG's IDAT payloads joined, on the capped allocator. */
typedef struct gathered
{
    litryn_allocator allocator;
    unsigned char *bytes;
    size_t length, capacity;
    bool failed;
} gathered;

static litryn_result gather(void *context, const unsigned char *bytes, size_t count)
{
    gathered *g = context;
    if (count > g->capacity - g->length)
    {
        size_t capacity = g->capacity ? g->capacity : 256;
        while (capacity - g->length < count)
        {
            if (capacity > SIZE_MAX / 2)
            {
                g->failed = true;
                return LITRYN_ERROR_LIMIT;
            }
            capacity *= 2;
        }
        unsigned char *grown = NULL;
        if (litryn_allocate(g->allocator, capacity, 1, (void **)&grown) != LITRYN_OK)
        {
            g->failed = true;
            return LITRYN_ERROR_OUT_OF_MEMORY;
        }
        if (g->length)
        {
            memcpy(grown, g->bytes, g->length);
        }
        if (g->bytes)
        {
            litryn_deallocate(g->allocator, g->bytes, g->capacity, 1);
        }
        g->bytes = grown;
        g->capacity = capacity;
    }
    if (count) /* An empty first chunk leaves no storage. */
    {
        memcpy(g->bytes + g->length, bytes, count);
    }
    g->length += count;
    return LITRYN_OK;
}

static size_t passed_through; /* Admitted PNGs whose own stream inflated. */

static void png_case(const mutant *m)
{
    capped *c = capped_make();
    const litryn_allocator a = capped_allocator(c);
    unsigned char *bytes = exact(a, m);
    litryn_png_refusal profile = LITRYN_PNG_ADMITTED;
    const litryn_result read = litryn_png_profile_read(bytes, m->size, &profile);
    CHECK(read == LITRYN_OK || read == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK((read == LITRYN_OK) == (profile == LITRYN_PNG_ADMITTED));
    litryn_png_header header = {0};
    const litryn_result sized = litryn_png_header_read(bytes, m->size, &header);
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why;
    const litryn_raster_limits limits = {SIZE_MAX, SIZE_MAX, SIZE_MAX, UINT32_MAX};
    const litryn_result r =
        litryn_raster_image_create(a, bytes, m->size, limits, NULL, &image, &why);
    CHECK(documented(r));
    if (r == LITRYN_OK)
    {
        /* What the provider admits the graph admits, at the same size and in the same colours. */
        const litryn_raster_view view = litryn_raster_image_view(image);
        CHECK(read == LITRYN_OK && sized == LITRYN_OK);
        CHECK(view.width == header.width && view.height == header.height);
        litryn_image_colour colour;
        litryn_image_colour_refusal tinted = LITRYN_IMAGE_COLOUR_ADMITTED;
        CHECK(litryn_image_colour_read(a, bytes, m->size, &colour, &tinted) == LITRYN_OK);
        CHECK(colour.orientation == view.image_colour.orientation &&
              colour.space == view.image_colour.space &&
              colour.components == view.image_colour.components &&
              colour.srgb == view.image_colour.srgb &&
              colour.profile_bytes == view.image_colour.profile_bytes);
        /* A file PDF output passes through (its own zlib stream) inflates by core's inflater,
         * which a PDF reader stands for, to exactly its filtered rows. */
        litryn_png_look look;
        CHECK(litryn_png_look_read(bytes, m->size, &look) == LITRYN_OK);
        if (look.direct)
        {
            gathered g = {a, NULL, 0, 0, false};
            CHECK(litryn_png_data_each(bytes, m->size, &look, gather, &g) == LITRYN_OK || g.failed);
            const size_t row =
                ((size_t)view.width * (look.colour_type == 2 ? 3 : 1) * look.depth + 7) / 8;
            const size_t rows = (row + 1) * view.height;
            unsigned char *out = NULL;
            if (!g.failed && rows < CAP &&
                litryn_allocate(a, rows + 1, 1, (void **)&out) == LITRYN_OK)
            {
                size_t written = 0;
                CHECK(litryn_pdf_inflate(g.bytes, g.length, out, rows + 1, &written) == LITRYN_OK &&
                      written == rows);
                litryn_deallocate(a, out, rows + 1, 1);
                ++passed_through;
            }
            if (g.bytes)
            {
                litryn_deallocate(a, g.bytes, g.capacity, 1);
            }
        }
        litryn_raster_image_destroy(image);
        ++admitted[1];
    }
    else
    {
        /* A refusal the profile gives is the provider's, unless the edit made the bytes another
         * format's signature (a `<` for the PNG's first byte is an SVG's), which the provider
         * then reads as that format, as the graph does. */
        const bool other = litryn_jpeg_signature(bytes, m->size) ||
                           litryn_pdf_signature(bytes, m->size) ||
                           litryn_svg_signature(bytes, m->size);
        CHECK(read == LITRYN_OK || other || why.png == profile);
        /* A colour refusal is the graph's reader's, for the same reason. */
        if (why.colour != LITRYN_IMAGE_COLOUR_ADMITTED)
        {
            litryn_image_colour colour;
            litryn_image_colour_refusal tinted = LITRYN_IMAGE_COLOUR_ADMITTED;
            CHECK(litryn_image_colour_read(a, bytes, m->size, &colour, &tinted) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  tinted == why.colour);
        }
        CHECK(read != LITRYN_OK || why.png == LITRYN_PNG_DAMAGED || why.png == LITRYN_PNG_ADMITTED);
        deeper[1] += read == LITRYN_OK;
        ++refused[1];
    }
    litryn_deallocate(a, bytes, m->size ? m->size : 1, 1);
    settled(c);
}

static void pdf_case(const mutant *m)
{
    capped *c = capped_make();
    const litryn_allocator a = capped_allocator(c);
    unsigned char *bytes = exact(a, m);
    for (size_t page = 1; page <= 2; ++page)
    {
        litryn_pdf_page out;
        litryn_pdf_refusal why = LITRYN_PDF_ADMITTED;
        const litryn_result r = litryn_pdf_page_read(
            a, bytes, m->size, page, (litryn_pdf_box)below(5), CAP, page == 1, &out, &why);
        CHECK(documented(r));
        CHECK((r == LITRYN_ERROR_INVALID_ARGUMENT || r == LITRYN_ERROR_LIMIT) ==
              (why != LITRYN_PDF_ADMITTED));
        if (r == LITRYN_OK && page == 1)
        {
            litryn_pdf_page_release(a, &out);
        }
        ++(r == LITRYN_OK ? admitted : refused)[2];
        /* PDF/X-4's scan of the same page (OUTPUT "PDF/X-4"): it reads or refuses as
         * the page does, its flags only the five it names, and leaves nothing allocated. */
        unsigned flags = 0;
        why = LITRYN_PDF_ADMITTED;
        const litryn_result x = litryn_pdf_page_pdfx(a, bytes, m->size, page,
                                                     (litryn_pdf_box)below(5), CAP, &flags, &why);
        CHECK(documented(x));
        CHECK(
            !(flags & ~(unsigned)(LITRYN_PDF_X_RGB | LITRYN_PDF_X_FORBIDDEN | LITRYN_PDF_X_UNREAD |
                                  LITRYN_PDF_X_ICC_43 | LITRYN_PDF_X_ICC_44)));
    }
    litryn_deallocate(a, bytes, m->size ? m->size : 1, 1);
    settled(c);
}

static void svg_case(const mutant *m)
{
    capped *c = capped_make();
    const litryn_allocator a = capped_allocator(c);
    unsigned char *bytes = exact(a, m);
    litryn_svg_drawing drawing;
    litryn_svg_refusal why = LITRYN_SVG_ADMITTED;
    const litryn_result r =
        litryn_svg_read(a, bytes, m->size, CAP, LITRYN_SVG_ITEMS, true, &drawing, &why);
    CHECK(documented(r));
    CHECK((r == LITRYN_ERROR_INVALID_ARGUMENT || r == LITRYN_ERROR_LIMIT) ==
          (why != LITRYN_SVG_ADMITTED));
    if (r == LITRYN_OK)
    {
        litryn_svg_release(a, &drawing);
    }
    ++(r == LITRYN_OK ? admitted : refused)[3];
    litryn_deallocate(a, bytes, m->size ? m->size : 1, 1);
    settled(c);
}

/* A TIFF's edits: one IFD0 entry's type, count or value changed, a byte of the data it names (a
 * strip's or a value's), or a blind edit. */
static void tiff_edit(mutant *m)
{
    if (m->size < 8 || below(4) == 0)
    {
        blind(m);
        return;
    }
    const bool little = m->bytes[0] == 'I';
    const uint32_t ifd = little ? (uint32_t)m->bytes[4] | (uint32_t)m->bytes[5] << 8 |
                                      (uint32_t)m->bytes[6] << 16 | (uint32_t)m->bytes[7] << 24
                                : be32(m->bytes + 4);
    if (ifd > m->size || m->size - ifd < 14)
    {
        blind(m);
        return;
    }
    const unsigned n = little ? (unsigned)(m->bytes[ifd] | m->bytes[ifd + 1] << 8)
                              : (unsigned)(m->bytes[ifd] << 8 | m->bytes[ifd + 1]);
    const size_t entries = n < (m->size - ifd - 2) / 12 ? n : (m->size - ifd - 2) / 12;
    if (!entries)
    {
        blind(m);
        return;
    }
    unsigned char *e = m->bytes + ifd + 2 + 12 * below(entries);
    switch (below(4))
    {
        case 0:
            e[little ? 2 : 3] = (unsigned char)(1 + below(13));
            break;
        case 1:
            e[little ? 4 : 7] =
                (unsigned char)(below(3) ? e[little ? 4 : 7] + 1u : (unsigned)next());
            break;
        case 2:
            e[8 + below(4)] = (unsigned char)next();
            break;
        default:
            /* Inside the data before the IFD, where the strips stand. */
            m->bytes[8 + below(ifd > 8 ? ifd - 8 : 1)] ^= (unsigned char)(1u << below(8));
            break;
    }
}

static litryn_result tiff_row(void *user, uint32_t y, const unsigned char *samples)
{
    uint32_t *next_row = user;
    CHECK(y == (*next_row)++ && samples);
    return LITRYN_OK;
}

static void tiff_case(const mutant *m)
{
    capped *c = capped_make();
    const litryn_allocator a = capped_allocator(c);
    unsigned char *bytes = exact(a, m);
    litryn_tiff_header h;
    const litryn_result read = litryn_tiff_header_read(bytes, m->size, &h);
    CHECK((read == LITRYN_OK) == (h.refusal == LITRYN_TIFF_ADMITTED));
    CHECK(read == LITRYN_OK || read == LITRYN_ERROR_INVALID_ARGUMENT);
    if (read == LITRYN_OK)
    {
        CHECK(h.extent <= m->size && h.orientation >= 1 && h.orientation <= 8);
        CHECK(h.profile_length == 0 || h.profile + h.profile_length <= m->size);
        uint32_t rows = 0;
        size_t peak = 0;
        litryn_tiff_refusal why = LITRYN_TIFF_ADMITTED;
        const litryn_result r =
            litryn_tiff_decode(a, bytes, m->size, &h, CAP, tiff_row, &rows, &peak, &why);
        CHECK(documented(r) && peak <= CAP);
        CHECK(r == LITRYN_OK ? rows == h.height && why == LITRYN_TIFF_ADMITTED
                             : r == LITRYN_ERROR_OUT_OF_MEMORY || why != LITRYN_TIFF_ADMITTED);
        deeper[2] += r != LITRYN_OK;
        ++(r == LITRYN_OK ? admitted : refused)[4];
    }
    else
    {
        ++refused[4];
    }
    litryn_deallocate(a, bytes, m->size ? m->size : 1, 1);
    settled(c);
}

static mutant m;

static void seed(const unsigned char *bytes, size_t size)
{
    CHECK(size <= MUTANT_BYTES);
    memcpy(m.bytes, bytes, size);
    m.size = size;
}

/* What a camera or a colour-managed export adds, so the orientation, resolution and colour readers
 * are reached in every mutant that keeps them (image_colour.h): a JPEG's Exif APP1 (orientation 6,
 * 300 per inch), an XMP APP1 stating a resolution and a header-only display profile in APP2 for
 * its components; a PNG's gAMA and cHRM, an eXIf, or an iCCP of such a profile in stored zlib. */
static void icc_header(unsigned char p[160], const char *space)
{
    memset(p, 0, 160);
    put32(p, 160);
    put32(p + 8, 0x02100000u);
    memcpy(p + 12, "mntr", 4);
    memcpy(p + 16, space, 4);
    memcpy(p + 20, "XYZ ", 4);
    memcpy(p + 36, "acsp", 4);
}

static void jpeg_tag(mutant *t, unsigned components)
{
    unsigned char extra[600];
    size_t n = 0;
    static const unsigned char exif[] = {
        0xFF, 0xE1, 0, 78, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 4,
        /* Orientation 6; XResolution and YResolution at 62; ResolutionUnit 2. */
        0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0x01, 0x1A, 0, 5, 0, 0, 0, 1, 0, 0, 0, 62, 0x01,
        0x1B, 0, 5, 0, 0, 0, 1, 0, 0, 0, 62, 0x01, 0x28, 0, 3, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0,
        0, 0, 1, 44, 0, 0, 0, 1};
    memcpy(extra, exif, sizeof(exif));
    n += sizeof(exif);
    static const char xmp[] = "http://ns.adobe.com/xap/1.0/\0<x:xmpmeta><rdf:Description "
                              "tiff:XResolution=\"300/1\" tiff:YResolution=\"300/1\" "
                              "tiff:ResolutionUnit=\"2\"/></x:xmpmeta>";
    extra[n++] = 0xFF;
    extra[n++] = 0xE1;
    extra[n++] = 0;
    extra[n++] = (unsigned char)(sizeof(xmp) - 1 + 2);
    memcpy(extra + n, xmp, sizeof(xmp) - 1);
    n += sizeof(xmp) - 1;
    static const unsigned char app2[] = {0xFF, 0xE2, 0,   176, 'I', 'C', 'C', '_', 'P',
                                         'R',  'O',  'F', 'I', 'L', 'E', 0,   1,   1};
    memcpy(extra + n, app2, sizeof(app2));
    n += sizeof(app2);
    icc_header(extra + n, components == 1 ? "GRAY" : components == 3 ? "RGB " : "CMYK");
    n += 160;
    if (t->size < 2 || t->size + n > MUTANT_BYTES)
    {
        return;
    }
    memmove(t->bytes + 2 + n, t->bytes + 2, t->size - 2);
    memcpy(t->bytes + 2, extra, n);
    t->size += n;
}

static void png_tag(mutant *t, unsigned kind)
{
    if (t->size < 33)
    {
        return;
    }
    if (kind == 1)
    {
        unsigned char gamma[4], chrm[32];
        put32(gamma, 100000);
        static const uint32_t rec709[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
        for (size_t k = 0; k < 8; ++k)
        {
            put32(chrm + 4 * k, rec709[k]);
        }
        insert_chunk(t, 33, "cHRM", chrm, 32);
        insert_chunk(t, 33, "gAMA", gamma, 4);
    }
    else if (kind == 2)
    {
        static const unsigned char exif[] = {77, 77, 0, 42, 0, 0, 0, 8, 0, 1, 1, 18, 0,
                                             3,  0,  0, 0,  1, 0, 6, 0, 0, 0, 0, 0,  0};
        insert_chunk(t, 33, "eXIf", exif, sizeof(exif));
    }
    else
    {
        /* A name, NUL, method 0, and the profile as one stored deflate block. */
        const unsigned type = t->bytes[25];
        unsigned char data[3 + 2 + 5 + 160 + 4] = {'p', 0, 0, 0x78, 0x01, 1, 160, 0, 0x5F, 0xFF};
        icc_header(data + 10, type == 0 || type == 4 ? "GRAY" : "RGB ");
        uint32_t a = 1, b = 0;
        for (size_t i = 0; i < 160; ++i)
        {
            a = (a + data[10 + i]) % 65521;
            b = (b + a) % 65521;
        }
        put32(data + 170, (b << 16) | a);
        insert_chunk(t, 33, "iCCP", data, sizeof(data));
    }
}

int main(void)
{
    const char *scale = getenv("LITRYN_FUZZ_ROUNDS");
    const unsigned long rounds = scale ? strtoul(scale, NULL, 10) : 1;
    CHECK(rounds > 0);
    for (unsigned long round = 0; round < rounds; ++round)
    {
        for (size_t i = 0; i < sizeof(jpeg_fixtures) / sizeof(jpeg_fixtures[0]); ++i)
        {
            for (unsigned k = 0; k < 400; ++k)
            {
                seed(jpeg_fixtures[i].bytes, jpeg_fixtures[i].size);
                if (k % 2)
                {
                    litryn_jpeg_header h;
                    if (litryn_jpeg_header_read(m.bytes, m.size, &h) == LITRYN_OK)
                    {
                        jpeg_tag(&m, h.components);
                    }
                }
                for (size_t edits = 1 + below(3); edits; --edits)
                {
                    jpeg_edit(&m);
                }
                jpeg_case(&m);
            }
        }
        for (size_t i = 0; i < sizeof(png_seeds) / sizeof(png_seeds[0]); ++i)
        {
            for (unsigned k = 0; k < 2000; ++k)
            {
                seed(png_seeds[i].bytes, png_seeds[i].size);
                if (k % 4)
                {
                    png_tag(&m, k % 4);
                }
                for (size_t edits = 1 + below(3); edits; --edits)
                {
                    png_edit(&m);
                }
                png_case(&m);
            }
        }
        for (size_t i = 0; i < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++i)
        {
            for (unsigned k = 0; k < 400; ++k)
            {
                seed(tiff_fixtures[i].bytes, tiff_fixtures[i].size);
                for (size_t edits = 1 + below(3); edits; --edits)
                {
                    tiff_edit(&m);
                }
                tiff_case(&m);
            }
        }
        for (size_t i = 0; i < sizeof(pdf_fixtures) / sizeof(pdf_fixtures[0]); ++i)
        {
            for (unsigned k = 0; k < 500; ++k)
            {
                seed(pdf_fixtures[i].bytes, pdf_fixtures[i].size);
                for (size_t edits = 1 + below(4); edits; --edits)
                {
                    pdf_edit(&m);
                }
                pdf_case(&m);
            }
        }
        for (size_t i = 0; i < sizeof(svg_fixtures) / sizeof(svg_fixtures[0]); ++i)
        {
            for (unsigned k = 0; k < 500; ++k)
            {
                seed(svg_fixtures[i].bytes, svg_fixtures[i].size);
                for (size_t edits = 1 + below(4); edits; --edits)
                {
                    svg_edit(&m);
                }
                svg_case(&m);
            }
        }
    }
    /* Every reader both admitted and refused mutants: the edits reach past the first check. */
    for (size_t k = 0; k < 5; ++k)
    {
        CHECK(admitted[k] && refused[k]);
    }
    CHECK(deeper[0] && deeper[1] && deeper[2] && passed_through);
    printf("PASS image fuzz: %zu/%zu JPEG, %zu/%zu PNG, %zu/%zu TIFF, %zu/%zu PDF, %zu/%zu SVG "
           "admitted/refused (%zu JPEG, %zu PNG and %zu TIFF refused past the header; %zu PNG "
           "streams passed through to PDF inflate to their rows), the readers agreeing, in bounds "
           "and leaving nothing allocated\n",
           admitted[0], refused[0], admitted[1], refused[1], admitted[4], refused[4], admitted[2],
           refused[2], admitted[3], refused[3], deeper[0], deeper[1], deeper[2], passed_through);
    return 0;
}
