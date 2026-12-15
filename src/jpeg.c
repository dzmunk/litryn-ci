#include "jpeg.h"

#include "exif.h"

#include <string.h>

/* A refusal: why, in the decoder or header, and INVALID_ARGUMENT (LIMIT for memory). */
#define REFUSE(d, why) return refuse(&(d)->refusal, (why))
#define TRY(expression) \
    do \
    { \
        const litryn_result try_result_ = (expression); \
        if (try_result_ != LITRYN_OK) \
        { \
            return try_result_; \
        } \
    } while (0)

static litryn_result refuse(litryn_jpeg_refusal *at, litryn_jpeg_refusal why)
{
    if (*at == LITRYN_JPEG_ADMITTED)
    {
        *at = why;
    }
    return why == LITRYN_JPEG_LIMIT ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT;
}

static unsigned be16(const unsigned char *p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

/* The zigzag order: natural (row-major) position of the k-th coefficient. */
static const unsigned char natural[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

bool litryn_jpeg_signature(const unsigned char *bytes, size_t count)
{
    return bytes && count >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF;
}

/* One segment of the marker sequence: its marker, and for one with a length its payload. */
typedef struct segment
{
    unsigned marker;
    const unsigned char *payload;
    size_t length;
} segment;

static bool standalone(unsigned marker)
{
    return marker == 0xD8 || marker == 0xD9 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7);
}

/* The segment at *at (fill bytes 0xFF before its marker allowed), *at moved past it. */
static bool next_segment(const unsigned char *p, size_t n, size_t *at, segment *s)
{
    size_t i = *at;
    if (i >= n || p[i] != 0xFF)
    {
        return false;
    }
    while (i < n && p[i] == 0xFF)
    {
        ++i;
    }
    if (i >= n || p[i] == 0x00)
    {
        return false;
    }
    s->marker = p[i++];
    s->payload = NULL;
    s->length = 0;
    if (!standalone(s->marker))
    {
        if (n - i < 2 || be16(p + i) < 2 || be16(p + i) > n - i)
        {
            return false;
        }
        s->length = be16(p + i) - 2;
        s->payload = p + i + 2;
        i += 2 + s->length;
    }
    *at = i;
    return true;
}

/* Whether the segment walk stopped at *at because the bytes end there: nothing left, fill bytes
 * to the end, a marker with no room for its length, or a length past the end. */
static bool ends_early(const unsigned char *p, size_t n, size_t at)
{
    size_t i = at;
    while (i < n && p[i] == 0xFF)
    {
        ++i;
    }
    if (i >= n)
    {
        return true;
    }
    if (i == at || p[i] == 0x00 || standalone(p[i]))
    {
        return false;
    }
    ++i;
    return n - i < 2 || be16(p + i) > n - i;
}

/* A frame's components, as its SOF gives them. */
typedef struct frame_component
{
    unsigned id, h, v, tq;
} frame_component;

typedef struct frame_info
{
    uint32_t width, height;
    unsigned count, hmax, vmax;
    frame_component c[4];
} frame_info;

static bool coding_marker(unsigned m)
{
    /* Lossless, hierarchical and arithmetic processes, DAC and DNL. */
    return m == 0xC3 || (m >= 0xC5 && m <= 0xC7) || (m >= 0xC9 && m <= 0xCB) ||
           (m >= 0xCD && m <= 0xCF) || m == 0xCC || m == 0xDC || m == 0xDE || m == 0xDF;
}

static litryn_result read_frame(const segment *s, frame_info *f, litryn_jpeg_refusal *why)
{
    if (s->length < 6)
    {
        return refuse(why, LITRYN_JPEG_MALFORMED);
    }
    const unsigned char *p = s->payload;
    if (p[0] != 8)
    {
        return refuse(why, LITRYN_JPEG_CODING);
    }
    *f = (frame_info){.height = be16(p + 1), .width = be16(p + 3), .count = p[5]};
    if (!f->height)
    {
        return refuse(why, LITRYN_JPEG_CODING); /* Given later, by DNL. */
    }
    if (f->count == 2 || f->count > 4)
    {
        return refuse(why, LITRYN_JPEG_CODING);
    }
    if (!f->width || !f->count || s->length != 6 + 3 * (size_t)f->count)
    {
        return refuse(why, LITRYN_JPEG_MALFORMED);
    }
    for (unsigned i = 0; i < f->count; ++i)
    {
        frame_component *c = &f->c[i];
        *c = (frame_component){p[6 + 3 * i], p[7 + 3 * i] >> 4, p[7 + 3 * i] & 15, p[8 + 3 * i]};
        if (!c->h || c->h > 4 || !c->v || c->v > 4 || c->tq > 3)
        {
            return refuse(why, LITRYN_JPEG_MALFORMED);
        }
        for (unsigned j = 0; j < i; ++j)
        {
            if (f->c[j].id == c->id)
            {
                return refuse(why, LITRYN_JPEG_MALFORMED);
            }
        }
        f->hmax = c->h > f->hmax ? c->h : f->hmax;
        f->vmax = c->v > f->vmax ? c->v : f->vmax;
    }
    for (unsigned i = 0; i < f->count; ++i)
    {
        if (f->hmax % f->c[i].h || f->vmax % f->c[i].v)
        {
            return refuse(why, LITRYN_JPEG_CODING); /* Fractional sampling. */
        }
    }
    return LITRYN_OK;
}

/* The header's colour from its components, markers and names, as libjpeg decides it (a JFIF
 * segment means YCbCr, then an Adobe transform, then R, G and B names). A JFIF segment beside an
 * Adobe transform 0 is refused: a PDF reader follows the transform, libjpeg the JFIF segment. */
static bool colour_of(litryn_jpeg_header *h, const frame_info *f, bool jfif, int transform)
{
    h->components = f->count;
    if (f->count == 1)
    {
        h->colour = LITRYN_JPEG_GREY;
    }
    else if (f->count == 3)
    {
        const bool named = f->c[0].id == 'R' && f->c[1].id == 'G' && f->c[2].id == 'B';
        if (jfif && transform == 0)
        {
            return false;
        }
        h->colour = !jfif && (transform == 0 || (transform < 0 && named)) ? LITRYN_JPEG_RGB
                                                                          : LITRYN_JPEG_YCBCR;
    }
    else
    {
        h->colour = transform > 0 ? LITRYN_JPEG_YCCK : LITRYN_JPEG_CMYK;
    }
    return true;
}

/* The header, from SOI to the first SOS; *frame the frame read. */
static litryn_result header(const unsigned char *p, size_t n, litryn_jpeg_header *h,
                            frame_info *frame, litryn_icc_parts *parts)
{
    *h = (litryn_jpeg_header){0};
    litryn_jpeg_refusal *why = &h->refusal;
    if (!litryn_jpeg_signature(p, n))
    {
        return refuse(why, LITRYN_JPEG_MALFORMED);
    }
    size_t at = 2;
    bool have_frame = false;
    bool jfif = false;
    int transform = -1;
    litryn_icc_parts icc = {.count = 0};
    bool exif = false, xmp = false;
    litryn_image_resolution exif_resolution = {0}, xmp_resolution = {0};
    segment s;
    while (next_segment(p, n, &at, &s))
    {
        const unsigned m = s.marker;
        if (coding_marker(m))
        {
            return refuse(why, LITRYN_JPEG_CODING);
        }
        if (m == 0xC0 || m == 0xC1 || m == 0xC2)
        {
            if (have_frame)
            {
                return refuse(why, LITRYN_JPEG_MALFORMED);
            }
            TRY(read_frame(&s, frame, why));
            have_frame = true;
            h->width = frame->width;
            h->height = frame->height;
            h->progressive = m == 0xC2;
        }
        else if (m == 0xE0 && s.length >= 12 && !memcmp(s.payload, "JFIF\0", 5) && !jfif)
        {
            jfif = true;
            h->density_unit = s.payload[7];
            h->density[0] = (uint16_t)be16(s.payload + 8);
            h->density[1] = (uint16_t)be16(s.payload + 10);
            if (h->density_unit > 2 || (h->density_unit && (!h->density[0] || !h->density[1])))
            {
                return refuse(why, LITRYN_JPEG_MALFORMED);
            }
        }
        else if (m == 0xE1)
        {
            /* The first Exif segment and the first XMP packet, as readers take them. */
            static const char xmp_name[] = "http://ns.adobe.com/xap/1.0/";
            if (!exif && s.length >= 6 && !memcmp(s.payload, "Exif\0\0", 6))
            {
                exif = true;
                h->orientation = litryn_exif_orientation(s.payload + 6, s.length - 6);
                litryn_exif_resolution(s.payload + 6, s.length - 6, &exif_resolution);
            }
            else if (!xmp && s.length >= sizeof(xmp_name) &&
                     !memcmp(s.payload, xmp_name, sizeof(xmp_name)))
            {
                xmp = true;
                litryn_xmp_resolution(s.payload + sizeof(xmp_name), s.length - sizeof(xmp_name),
                                      &xmp_resolution);
            }
        }
        else if (m == 0xE2 && s.length >= 12 && !memcmp(s.payload, "ICC_PROFILE\0", 12))
        {
            /* Part `sequence` of `count`, each once, all of one count. */
            const unsigned sequence = s.length > 13 ? s.payload[12] : 0;
            const unsigned count = s.length > 13 ? s.payload[13] : 0;
            if (!sequence || sequence > count || (icc.count && icc.count != count) ||
                icc.bytes[sequence - 1])
            {
                return refuse(why, LITRYN_JPEG_PROFILE);
            }
            icc.count = count;
            icc.bytes[sequence - 1] = s.payload + 14;
            icc.lengths[sequence - 1] = s.length - 14;
            icc.total += s.length - 14;
            ++icc.seen;
        }
        else if (m == 0xEE && s.length >= 12 && !memcmp(s.payload, "Adobe", 5))
        {
            h->adobe = true;
            transform = s.payload[11];
        }
        else if (m == 0xDA)
        {
            if (!have_frame)
            {
                return refuse(why, LITRYN_JPEG_MALFORMED);
            }
            if (!colour_of(h, frame, jfif, transform))
            {
                return refuse(why, LITRYN_JPEG_MALFORMED);
            }
            /* Four components with no Adobe marker: readers disagree whether they are inverted. */
            if (h->components == 4 && !h->adobe)
            {
                return refuse(why, LITRYN_JPEG_CODING);
            }
            /* A profile for the samples' colours: grey, RGB (YCbCr too), or CMYK (YCCK too). */
            uint32_t size = 0;
            h->profile = icc.count != 0;
            h->verdict = h->profile ? litryn_icc_judge(&icc,
                                                       h->components == 1   ? LITRYN_ICC_GRAY
                                                       : h->components == 3 ? LITRYN_ICC_RGB
                                                                            : LITRYN_ICC_CMYK,
                                                       &size)
                                    : LITRYN_ICC_REFUSED;
            if (h->profile && h->verdict == LITRYN_ICC_REFUSED)
            {
                return refuse(why, LITRYN_JPEG_PROFILE);
            }
            if (parts)
            {
                *parts = icc;
            }
            h->orientation = h->orientation ? h->orientation : 1;
            h->resolution = h->density_unit        ? (litryn_image_resolution){h->density_unit,
                                                                               {h->density[0], 1},
                                                                               {h->density[1], 1}}
                            : exif_resolution.unit ? exif_resolution
                                                   : xmp_resolution;
            if (h->adobe && h->components != 4)
            {
                h->adobe = false; /* Inversion is the four-component convention alone. */
            }
            return LITRYN_OK;
        }
        else if (!(m == 0xDB || m == 0xC4 || m == 0xDD || (m >= 0xE0 && m <= 0xEF) || m == 0xFE))
        {
            return refuse(why, LITRYN_JPEG_MALFORMED);
        }
    }
    return refuse(why, ends_early(p, n, at) ? LITRYN_JPEG_TRUNCATED : LITRYN_JPEG_MALFORMED);
}

litryn_result litryn_jpeg_header_read(const unsigned char *bytes, size_t count,
                                      litryn_jpeg_header *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    frame_info frame;
    return header(bytes, count, out, &frame, NULL);
}

litryn_result litryn_jpeg_profile_parts(const unsigned char *bytes, size_t count,
                                        litryn_icc_parts *out)
{
    litryn_jpeg_header h;
    frame_info frame;
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY(header(bytes, count, &h, &frame, out));
    return h.profile ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Huffman tables: canonical codes by length (maxcode, offsets), and a lookup of the first
 * FAST bits: (length << 8) | symbol, 0 for a longer code. */
enum
{
    FAST = 9
};

typedef struct huffman
{
    bool defined;
    unsigned char values[256];
    int32_t maxcode[17];
    int32_t offset[17]; /* values index of a code of that length: code + offset. */
    uint16_t fast[1u << FAST];
} huffman;

typedef struct component
{
    unsigned id, h, v, tq;
    uint16_t quant[64];
    bool latched;    /* Its quantization table, taken at its first scan. */
    bool scanned;    /* Sequential: decoded in a scan. */
    uint32_t dw, dh; /* Its samples: ceil(width * h / hmax), likewise for height. */
    uint32_t bw, bh; /* Blocks holding them. */
    uint32_t pw, ph; /* Blocks of the MCUs (interleaved scans cover these). */
    int16_t *coefs;  /* Progressive: pw * ph blocks of 64. */
    size_t coef_bytes;
    unsigned char *plane; /* bw * 8 by bh * 8 samples. */
    size_t plane_bytes;
    int64_t dc;
    unsigned dct, act;
    signed char bits[64]; /* Progressive: the last Al of each coefficient, -1 none yet. */
} component;

typedef struct decoder
{
    litryn_allocator allocator;
    size_t budget, live, peak;
    const unsigned char *p;
    size_t n, at;
    litryn_jpeg_header *header;
    litryn_jpeg_refusal refusal;
    uint16_t qt[4][64];
    bool qt_defined[4];
    huffman dc[4], ac[4];
    unsigned restart;
    frame_info frame;
    component c[4];
    uint32_t mcux, mcuy;
    bool progressive;
    bool check; /* Checked only: no samples, no pixels (litryn_jpeg_decode with rgba NULL). */
    /* Entropy data: bits MSB first in acc, `bits` of them; marker once a marker or the end is
     * reached, which no bit is read past. */
    uint64_t acc;
    unsigned bits;
    bool marker;
    uint32_t eobrun;
} decoder;

static litryn_result take(decoder *d, size_t size, void **out)
{
    *out = NULL;
    if (!size)
    {
        return LITRYN_OK;
    }
    if (size > d->budget - d->live)
    {
        REFUSE(d, LITRYN_JPEG_LIMIT);
    }
    TRY(litryn_allocate(d->allocator, size, _Alignof(max_align_t), out));
    d->live += size;
    d->peak = d->live > d->peak ? d->live : d->peak;
    return LITRYN_OK;
}

static void give(decoder *d, void *memory, size_t size)
{
    if (memory)
    {
        litryn_deallocate(d->allocator, memory, size, _Alignof(max_align_t));
        d->live -= size;
    }
}

static litryn_result define_quant(decoder *d, const segment *s)
{
    size_t i = 0;
    while (i < s->length)
    {
        const unsigned pq = s->payload[i] >> 4;
        const unsigned tq = s->payload[i] & 15;
        const size_t size = pq ? 128 : 64;
        if (pq > 1 || tq > 3 || s->length - i - 1 < size)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        for (size_t k = 0; k < 64; ++k)
        {
            const unsigned char *q = s->payload + i + 1 + (pq ? 2 * k : k);
            const unsigned value = pq ? be16(q) : q[0];
            if (!value)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            d->qt[tq][natural[k]] = (uint16_t)value;
        }
        d->qt_defined[tq] = true;
        i += 1 + size;
    }
    return LITRYN_OK;
}

static litryn_result define_huffman(decoder *d, const segment *s)
{
    size_t i = 0;
    while (i < s->length)
    {
        if (s->length - i < 17)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        const unsigned tc = s->payload[i] >> 4;
        const unsigned th = s->payload[i] & 15;
        if (tc > 1 || th > 3)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        const unsigned char *counts = s->payload + i + 1;
        size_t total = 0;
        for (unsigned l = 0; l < 16; ++l)
        {
            total += counts[l];
        }
        if (total > 256 || s->length - i - 17 < total)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        huffman *t = tc ? &d->ac[th] : &d->dc[th];
        *t = (huffman){.defined = true};
        memcpy(t->values, s->payload + i + 17, total);
        if (!tc)
        {
            for (size_t k = 0; k < total; ++k)
            {
                if (t->values[k] > 15)
                {
                    REFUSE(d, LITRYN_JPEG_MALFORMED); /* A DC difference has at most 15 bits. */
                }
            }
        }
        int32_t code = 0;
        size_t k = 0;
        for (unsigned l = 1; l <= 16; ++l)
        {
            const unsigned count = counts[l - 1];
            t->offset[l] = (int32_t)k - code;
            for (unsigned j = 0; j < count; ++j, ++k, ++code)
            {
                if (l <= FAST)
                {
                    const unsigned shift = FAST - l;
                    for (unsigned f = 0; f < (1u << shift); ++f)
                    {
                        t->fast[((unsigned)code << shift) | f] =
                            (uint16_t)((l << 8) | t->values[k]);
                    }
                }
            }
            t->maxcode[l] = count ? code - 1 : -1;
            if (code > (int32_t)(1u << l))
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED); /* More codes than the length holds. */
            }
            code <<= 1;
        }
        i += 17 + total;
    }
    return LITRYN_OK;
}

static void fill(decoder *d)
{
    while (d->bits <= 56 && !d->marker)
    {
        if (d->at >= d->n)
        {
            d->marker = true;
            return;
        }
        const unsigned char b = d->p[d->at];
        if (b == 0xFF)
        {
            if (d->at + 1 >= d->n || d->p[d->at + 1] != 0x00)
            {
                d->marker = true;
                return;
            }
            d->at += 2;
        }
        else
        {
            ++d->at;
        }
        d->acc |= (uint64_t)b << (56 - d->bits);
        d->bits += 8;
    }
}

static litryn_result get_bits(decoder *d, unsigned n, unsigned *out)
{
    if (!n)
    {
        *out = 0;
        return LITRYN_OK;
    }
    if (d->bits < n)
    {
        fill(d);
        if (d->bits < n)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED); /* Entropy data ends early. */
        }
    }
    *out = (unsigned)(d->acc >> (64 - n));
    d->acc <<= n;
    d->bits -= n;
    return LITRYN_OK;
}

static litryn_result decode(decoder *d, const huffman *t, unsigned *symbol)
{
    if (d->bits < 16)
    {
        fill(d);
    }
    if (d->bits >= FAST)
    {
        const uint16_t e = t->fast[d->acc >> (64 - FAST)];
        if (e)
        {
            const unsigned length = e >> 8;
            d->acc <<= length;
            d->bits -= length;
            *symbol = e & 255u;
            return LITRYN_OK;
        }
    }
    int32_t code = 0;
    for (unsigned l = 1; l <= 16; ++l)
    {
        unsigned bit;
        TRY(get_bits(d, 1, &bit));
        code = (code << 1) | (int32_t)bit;
        if (code <= t->maxcode[l])
        {
            *symbol = t->values[code + t->offset[l]];
            return LITRYN_OK;
        }
    }
    REFUSE(d, LITRYN_JPEG_MALFORMED); /* No such code. */
}

/* A value of s bits, sign-extended as T.81 F.2.2.1 gives it. */
static litryn_result receive(decoder *d, unsigned s, int32_t *out)
{
    unsigned v;
    TRY(get_bits(d, s, &v));
    *out = s && v < (1u << (s - 1)) ? (int32_t)v - (int32_t)(1u << s) + 1 : (int32_t)v;
    return LITRYN_OK;
}

/* Arithmetic shift right by n of a value that may be negative: the floor, as libjpeg's
 * RIGHT_SHIFT on two's complement. */
static int64_t shift_right(int64_t x, unsigned n)
{
    return x >= 0 ? x >> n : -((-x - 1) >> n) - 1;
}

#define DESCALE(x, n) shift_right((x) + ((int64_t)1 << ((n) - 1)), (n))

/* libjpeg's IDCT range limit: a value already offset by 128 after the IDCT, wrapped to 10 bits. */
static unsigned char idct_limit(int64_t x)
{
    const unsigned t = (unsigned)((uint64_t)x & 1023u);
    return t < 128   ? (unsigned char)(t + 128)
           : t < 512 ? 255
           : t < 896 ? 0
                     : (unsigned char)(t - 896);
}

/* libjpeg's ISLOW inverse DCT (jidctint.c), with 64-bit arithmetic as on LP64 hosts. */
static void idct(const int32_t *in, const uint16_t *q, unsigned char *out, size_t stride)
{
    enum
    {
        CONST_BITS = 13,
        PASS1_BITS = 2
    };

    const int64_t F0_298 = 2446, F0_390 = 3196, F0_541 = 4433, F0_765 = 6270, F0_899 = 7373,
                  F1_175 = 9633, F1_501 = 12299, F1_847 = 15137, F1_961 = 16069, F2_053 = 16819,
                  F2_562 = 20995, F3_072 = 25172;
    int64_t ws[64];
    for (unsigned col = 0; col < 8; ++col)
    {
        const int32_t *i = in + col;
        const uint16_t *k = q + col;
        int64_t *w = ws + col;
        if (!i[8] && !i[16] && !i[24] && !i[32] && !i[40] && !i[48] && !i[56])
        {
            const int64_t dc = (int64_t)i[0] * k[0] * (1 << PASS1_BITS);
            for (unsigned r = 0; r < 8; ++r)
            {
                w[8 * r] = dc;
            }
            continue;
        }
        int64_t z2 = (int64_t)i[16] * k[16];
        int64_t z3 = (int64_t)i[48] * k[48];
        int64_t z1 = (z2 + z3) * F0_541;
        int64_t tmp2 = z1 + z3 * -F1_847;
        int64_t tmp3 = z1 + z2 * F0_765;
        z2 = (int64_t)i[0] * k[0];
        z3 = (int64_t)i[32] * k[32];
        int64_t tmp0 = (z2 + z3) * (1 << CONST_BITS);
        int64_t tmp1 = (z2 - z3) * (1 << CONST_BITS);
        const int64_t tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2,
                      tmp12 = tmp1 - tmp2;
        tmp0 = (int64_t)i[56] * k[56];
        tmp1 = (int64_t)i[40] * k[40];
        tmp2 = (int64_t)i[24] * k[24];
        tmp3 = (int64_t)i[8] * k[8];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        int64_t z4 = tmp1 + tmp3;
        const int64_t z5 = (z3 + z4) * F1_175;
        tmp0 *= F0_298;
        tmp1 *= F2_053;
        tmp2 *= F3_072;
        tmp3 *= F1_501;
        z1 *= -F0_899;
        z2 *= -F2_562;
        z3 = z3 * -F1_961 + z5;
        z4 = z4 * -F0_390 + z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;
        w[0] = DESCALE(tmp10 + tmp3, CONST_BITS - PASS1_BITS);
        w[56] = DESCALE(tmp10 - tmp3, CONST_BITS - PASS1_BITS);
        w[8] = DESCALE(tmp11 + tmp2, CONST_BITS - PASS1_BITS);
        w[48] = DESCALE(tmp11 - tmp2, CONST_BITS - PASS1_BITS);
        w[16] = DESCALE(tmp12 + tmp1, CONST_BITS - PASS1_BITS);
        w[40] = DESCALE(tmp12 - tmp1, CONST_BITS - PASS1_BITS);
        w[24] = DESCALE(tmp13 + tmp0, CONST_BITS - PASS1_BITS);
        w[32] = DESCALE(tmp13 - tmp0, CONST_BITS - PASS1_BITS);
    }
    for (unsigned row = 0; row < 8; ++row)
    {
        const int64_t *w = ws + 8 * row;
        unsigned char *o = out + row * stride;
        if (!w[1] && !w[2] && !w[3] && !w[4] && !w[5] && !w[6] && !w[7])
        {
            const unsigned char v = idct_limit(DESCALE(w[0], PASS1_BITS + 3));
            memset(o, v, 8);
            continue;
        }
        int64_t z2 = w[2];
        int64_t z3 = w[6];
        int64_t z1 = (z2 + z3) * F0_541;
        int64_t tmp2 = z1 + z3 * -F1_847;
        int64_t tmp3 = z1 + z2 * F0_765;
        int64_t tmp0 = (w[0] + w[4]) * (1 << CONST_BITS);
        int64_t tmp1 = (w[0] - w[4]) * (1 << CONST_BITS);
        const int64_t tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2,
                      tmp12 = tmp1 - tmp2;
        tmp0 = w[7];
        tmp1 = w[5];
        tmp2 = w[3];
        tmp3 = w[1];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        int64_t z4 = tmp1 + tmp3;
        const int64_t z5 = (z3 + z4) * F1_175;
        tmp0 *= F0_298;
        tmp1 *= F2_053;
        tmp2 *= F3_072;
        tmp3 *= F1_501;
        z1 *= -F0_899;
        z2 *= -F2_562;
        z3 = z3 * -F1_961 + z5;
        z4 = z4 * -F0_390 + z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;

        enum
        {
            SHIFT = CONST_BITS + PASS1_BITS + 3
        };

        o[0] = idct_limit(DESCALE(tmp10 + tmp3, SHIFT));
        o[7] = idct_limit(DESCALE(tmp10 - tmp3, SHIFT));
        o[1] = idct_limit(DESCALE(tmp11 + tmp2, SHIFT));
        o[6] = idct_limit(DESCALE(tmp11 - tmp2, SHIFT));
        o[2] = idct_limit(DESCALE(tmp12 + tmp1, SHIFT));
        o[5] = idct_limit(DESCALE(tmp12 - tmp1, SHIFT));
        o[3] = idct_limit(DESCALE(tmp13 + tmp0, SHIFT));
        o[4] = idct_limit(DESCALE(tmp13 - tmp0, SHIFT));
    }
}

static int16_t store(int64_t v)
{
    /* Stored as libjpeg's JCOEF, a 16-bit short: two's complement wrap. */
    const uint32_t u = (uint32_t)((uint64_t)v & 0xFFFFu);
    return (int16_t)(u >= 0x8000u ? (int32_t)u - 0x10000 : (int32_t)u);
}

/* A block decoded (coefficients in natural order) to its place in the component's samples, when
 * it holds any. */
static void place_block(component *c, const int32_t *coefs, uint32_t bx, uint32_t by)
{
    if (c->plane && bx < c->bw && by < c->bh) /* No plane when only checked. */
    {
        const size_t stride = (size_t)c->bw * 8;
        idct(coefs, c->quant, c->plane + (size_t)by * 8 * stride + (size_t)bx * 8, stride);
    }
}

static litryn_result sequential_block(decoder *d, component *c, uint32_t bx, uint32_t by)
{
    int32_t coefs[64] = {0};
    unsigned s;
    TRY(decode(d, &d->dc[c->dct], &s));
    int32_t diff = 0;
    TRY(receive(d, s, &diff));
    c->dc += diff;
    coefs[0] = store(c->dc);
    for (unsigned k = 1; k < 64; ++k)
    {
        unsigned rs;
        TRY(decode(d, &d->ac[c->act], &rs));
        const unsigned r = rs >> 4;
        s = rs & 15;
        if (s)
        {
            k += r;
            if (k > 63)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            int32_t v;
            TRY(receive(d, s, &v));
            coefs[natural[k]] = v;
        }
        else if (r == 15)
        {
            k += 15;
        }
        else
        {
            break;
        }
    }
    place_block(c, coefs, bx, by);
    return LITRYN_OK;
}

static int16_t *block_at(component *c, uint32_t bx, uint32_t by)
{
    return c->coefs + ((size_t)by * c->pw + bx) * 64;
}

static litryn_result progressive_block(decoder *d, component *c, int16_t *block, unsigned ss,
                                       unsigned se, unsigned ah, unsigned al)
{
    if (ss == 0)
    {
        if (!ah)
        {
            unsigned s;
            TRY(decode(d, &d->dc[c->dct], &s));
            int32_t diff = 0;
            TRY(receive(d, s, &diff));
            c->dc += diff;
            block[0] = store(c->dc * ((int64_t)1 << al));
        }
        else
        {
            unsigned bit;
            TRY(get_bits(d, 1, &bit));
            if (bit)
            {
                block[0] = store(block[0] | (1 << al));
            }
        }
        return LITRYN_OK;
    }
    if (!ah)
    {
        if (d->eobrun)
        {
            --d->eobrun;
            return LITRYN_OK;
        }
        for (unsigned k = ss; k <= se; ++k)
        {
            unsigned rs;
            TRY(decode(d, &d->ac[c->act], &rs));
            unsigned r = rs >> 4;
            const unsigned s = rs & 15;
            if (s)
            {
                k += r;
                if (k > se)
                {
                    REFUSE(d, LITRYN_JPEG_MALFORMED);
                }
                int32_t v;
                TRY(receive(d, s, &v));
                block[natural[k]] = store((int64_t)v * ((int64_t)1 << al));
            }
            else if (r == 15)
            {
                k += 15;
            }
            else
            {
                d->eobrun = 1u << r;
                if (r)
                {
                    unsigned extra;
                    TRY(get_bits(d, r, &extra));
                    d->eobrun += extra;
                }
                --d->eobrun;
                break;
            }
        }
        return LITRYN_OK;
    }
    /* Refinement (libjpeg's decode_mcu_AC_refine). */
    const int32_t p1 = 1 << al;
    const int32_t m1 = -p1;
    unsigned k = ss;
    if (!d->eobrun)
    {
        for (; k <= se; ++k)
        {
            unsigned rs;
            TRY(decode(d, &d->ac[c->act], &rs));
            int r = (int)(rs >> 4);
            int32_t s = (int32_t)(rs & 15);
            if (s)
            {
                if (s != 1)
                {
                    REFUSE(d, LITRYN_JPEG_MALFORMED);
                }
                unsigned bit;
                TRY(get_bits(d, 1, &bit));
                s = bit ? p1 : m1;
            }
            else if (r != 15)
            {
                d->eobrun = 1u << r;
                if (r)
                {
                    unsigned extra;
                    TRY(get_bits(d, (unsigned)r, &extra));
                    d->eobrun += extra;
                }
                break;
            }
            do
            {
                int16_t *coef = block + natural[k];
                if (*coef)
                {
                    unsigned bit;
                    TRY(get_bits(d, 1, &bit));
                    if (bit && !(*coef & p1))
                    {
                        *coef = store(*coef >= 0 ? *coef + p1 : *coef + m1);
                    }
                }
                else if (--r < 0)
                {
                    break;
                }
                ++k;
            } while (k <= se);
            if (s)
            {
                if (k > se)
                {
                    REFUSE(d, LITRYN_JPEG_MALFORMED);
                }
                block[natural[k]] = store(s);
            }
        }
    }
    if (d->eobrun)
    {
        for (; k <= se; ++k)
        {
            int16_t *coef = block + natural[k];
            if (*coef)
            {
                unsigned bit;
                TRY(get_bits(d, 1, &bit));
                if (bit && !(*coef & p1))
                {
                    *coef = store(*coef >= 0 ? *coef + p1 : *coef + m1);
                }
            }
        }
        --d->eobrun;
    }
    return LITRYN_OK;
}

/* Where entropy data ends, at a restart or the scan's end: only the last byte's padding is left
 * unread, and a marker follows. */
static litryn_result data_end(decoder *d)
{
    fill(d);
    if (!d->marker || d->bits >= 8)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED); /* Bytes no unit reads. */
    }
    d->acc = 0;
    d->bits = 0;
    return LITRYN_OK;
}

static litryn_result restart_marker(decoder *d, unsigned expected)
{
    TRY(data_end(d));
    size_t i = d->at;
    while (i < d->n && d->p[i] == 0xFF)
    {
        ++i;
    }
    if (i == d->at || i >= d->n || d->p[i] != 0xD0 + expected)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED);
    }
    d->at = i + 1;
    d->marker = false;
    d->eobrun = 0;
    for (unsigned j = 0; j < d->frame.count; ++j)
    {
        d->c[j].dc = 0;
    }
    return LITRYN_OK;
}

static litryn_result scan(decoder *d, const segment *s)
{
    const unsigned char *p = s->payload;
    if (s->length < 1)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED);
    }
    const unsigned ns = p[0];
    if (!ns || ns > 4 || s->length != 4 + 2 * (size_t)ns)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED);
    }
    component *in[4];
    for (unsigned i = 0; i < ns; ++i)
    {
        in[i] = NULL;
        for (unsigned j = 0; j < d->frame.count; ++j)
        {
            if (d->c[j].id == p[1 + 2 * i])
            {
                in[i] = &d->c[j];
                /* In the frame's order, once each. */
                for (unsigned k = 0; k < i; ++k)
                {
                    if (in[k] >= in[i])
                    {
                        REFUSE(d, LITRYN_JPEG_MALFORMED);
                    }
                }
            }
        }
        if (!in[i])
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        in[i]->dct = p[2 + 2 * i] >> 4;
        in[i]->act = p[2 + 2 * i] & 15;
        if (in[i]->dct > 3 || in[i]->act > 3)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
    }
    const unsigned ss = p[1 + 2 * ns];
    const unsigned se = p[2 + 2 * ns];
    const unsigned ah = p[3 + 2 * ns] >> 4;
    const unsigned al = p[3 + 2 * ns] & 15;
    if (d->progressive)
    {
        if (ss > se || se > 63 || (ss == 0 && se != 0) || (ss > 0 && ns != 1) || al > 13 ||
            (ah && al != ah - 1))
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        for (unsigned i = 0; i < ns; ++i)
        {
            signed char *bits = in[i]->bits;
            if (ss > 0 && bits[0] < 0)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED); /* AC before its DC. */
            }
            for (unsigned k = ss; k <= se; ++k)
            {
                if ((ah == 0) != (bits[k] < 0) || (ah && (unsigned)bits[k] != ah))
                {
                    REFUSE(d, LITRYN_JPEG_MALFORMED); /* Out of progression. */
                }
                bits[k] = (signed char)al;
            }
        }
    }
    else if (ss != 0 || se != 63 || ah || al)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED);
    }
    for (unsigned i = 0; i < ns; ++i)
    {
        component *c = in[i];
        if (!d->progressive)
        {
            if (c->scanned)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            c->scanned = true;
        }
        if (!c->latched)
        {
            if (!d->qt_defined[c->tq])
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            memcpy(c->quant, d->qt[c->tq], sizeof(c->quant));
            c->latched = true;
        }
        const bool dc_needed = ss == 0 && !ah;
        const bool ac_needed = d->progressive ? ss > 0 : true;
        if ((dc_needed && !d->dc[c->dct].defined) || (ac_needed && !d->ac[c->act].defined))
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        c->dc = 0;
    }
    d->eobrun = 0;
    d->acc = 0;
    d->bits = 0;
    d->marker = false;
    const bool single = ns == 1;
    const uint32_t ux = single ? in[0]->bw : d->mcux;
    const uint32_t uy = single ? in[0]->bh : d->mcuy;
    const unsigned interval = d->restart;
    uint64_t done = 0;
    unsigned next_restart = 0;
    for (uint32_t my = 0; my < uy; ++my)
    {
        for (uint32_t mx = 0; mx < ux; ++mx)
        {
            if (interval && done && done % interval == 0)
            {
                TRY(restart_marker(d, next_restart));
                next_restart = (next_restart + 1) & 7;
            }
            ++done;
            for (unsigned i = 0; i < ns; ++i)
            {
                component *c = in[i];
                const unsigned bh = single ? 1 : c->h;
                const unsigned bv = single ? 1 : c->v;
                for (unsigned y = 0; y < bv; ++y)
                {
                    for (unsigned x = 0; x < bh; ++x)
                    {
                        const uint32_t bx = mx * bh + x;
                        const uint32_t by = my * bv + y;
                        if (d->progressive)
                        {
                            TRY(progressive_block(d, c, block_at(c, bx, by), ss, se, ah, al));
                        }
                        else
                        {
                            TRY(sequential_block(d, c, bx, by));
                        }
                    }
                }
            }
        }
    }
    if (d->eobrun)
    {
        REFUSE(d, LITRYN_JPEG_MALFORMED); /* An end-of-band run past the scan's blocks. */
    }
    return data_end(d);
}

static litryn_result start_frame(decoder *d)
{
    const frame_info *f = &d->frame;
    d->mcux = (f->width + 8 * f->hmax - 1) / (8 * f->hmax);
    d->mcuy = (f->height + 8 * f->vmax - 1) / (8 * f->vmax);
    for (unsigned i = 0; i < f->count; ++i)
    {
        component *c = &d->c[i];
        *c = (component){.id = f->c[i].id, .h = f->c[i].h, .v = f->c[i].v, .tq = f->c[i].tq};
        memset(c->bits, -1, sizeof(c->bits));
        c->dw = (uint32_t)(((uint64_t)f->width * c->h + f->hmax - 1) / f->hmax);
        c->dh = (uint32_t)(((uint64_t)f->height * c->v + f->vmax - 1) / f->vmax);
        c->bw = (c->dw + 7) / 8;
        c->bh = (c->dh + 7) / 8;
        c->pw = d->mcux * c->h;
        c->ph = d->mcuy * c->v;
        if (d->progressive)
        {
            const size_t blocks = (size_t)c->pw * c->ph;
            if (blocks > SIZE_MAX / 128)
            {
                REFUSE(d, LITRYN_JPEG_LIMIT);
            }
            c->coef_bytes = blocks * 128;
            TRY(take(d, c->coef_bytes, (void **)&c->coefs));
            memset(c->coefs, 0, c->coef_bytes);
        }
        else if (!d->check)
        {
            c->plane_bytes = (size_t)c->bw * 8 * c->bh * 8;
            TRY(take(d, c->plane_bytes, (void **)&c->plane));
            memset(c->plane, 0, c->plane_bytes);
        }
    }
    return LITRYN_OK;
}

/* Progressive: each component's samples from its coefficients, its coefficients released before
 * the next one's samples are taken. */
static litryn_result finish_progressive(decoder *d)
{
    for (unsigned i = 0; i < d->frame.count; ++i)
    {
        component *c = &d->c[i];
        if (c->bits[0] < 0)
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED); /* A component no scan reached. */
        }
        if (d->check)
        {
            give(d, c->coefs, c->coef_bytes);
            c->coefs = NULL;
            continue;
        }
        c->plane_bytes = (size_t)c->bw * 8 * c->bh * 8;
        TRY(take(d, c->plane_bytes, (void **)&c->plane));
        int32_t coefs[64];
        for (uint32_t by = 0; by < c->bh; ++by)
        {
            for (uint32_t bx = 0; bx < c->bw; ++bx)
            {
                const int16_t *b = block_at(c, bx, by);
                for (unsigned k = 0; k < 64; ++k)
                {
                    coefs[k] = b[k];
                }
                place_block(c, coefs, bx, by);
            }
        }
        give(d, c->coefs, c->coef_bytes);
        c->coefs = NULL;
    }
    return LITRYN_OK;
}

static const unsigned char *sample_row(const component *c, uint32_t row)
{
    return c->plane + (size_t)(row < c->dh ? row : c->dh - 1) * c->bw * 8;
}

/* Row y of a component at the image's sampling, into out (at least hmax/h * dw samples): fancy
 * upsampling as libjpeg-turbo's h2v1, h2v2 and h1v2, replication otherwise. */
static const unsigned char *upsampled(const decoder *d, const component *c, uint32_t y,
                                      unsigned char *out)
{
    const unsigned hs = d->frame.hmax / c->h;
    const unsigned vs = d->frame.vmax / c->v;
    const uint32_t w = c->dw;
    if (hs == 1 && vs == 1)
    {
        return sample_row(c, y);
    }
    if (hs == 2 && vs == 1 && w > 2)
    {
        const unsigned char *in = sample_row(c, y);
        unsigned char *o = out;
        *o++ = in[0];
        *o++ = (unsigned char)((in[0] * 3 + in[1] + 2) >> 2);
        for (uint32_t x = 1; x + 1 < w; ++x)
        {
            const unsigned v = in[x] * 3u;
            *o++ = (unsigned char)((v + in[x - 1] + 1) >> 2);
            *o++ = (unsigned char)((v + in[x + 1] + 2) >> 2);
        }
        *o++ = (unsigned char)((in[w - 1] * 3 + in[w - 2] + 1) >> 2);
        *o = in[w - 1];
        return out;
    }
    if (hs == 2 && vs == 2 && w > 2)
    {
        const uint32_t iy = y / 2;
        const unsigned char *in0 = sample_row(c, iy);
        const unsigned char *in1 = sample_row(c, y & 1 ? iy + 1 : iy ? iy - 1 : 0);
        unsigned char *o = out;
        unsigned this_sum = in0[0] * 3u + in1[0];
        unsigned next_sum = in0[1] * 3u + in1[1];
        *o++ = (unsigned char)((this_sum * 4 + 8) >> 4);
        *o++ = (unsigned char)((this_sum * 3 + next_sum + 7) >> 4);
        unsigned last_sum = this_sum;
        this_sum = next_sum;
        for (uint32_t x = 2; x < w; ++x)
        {
            next_sum = in0[x] * 3u + in1[x];
            *o++ = (unsigned char)((this_sum * 3 + last_sum + 8) >> 4);
            *o++ = (unsigned char)((this_sum * 3 + next_sum + 7) >> 4);
            last_sum = this_sum;
            this_sum = next_sum;
        }
        *o++ = (unsigned char)((this_sum * 3 + last_sum + 8) >> 4);
        *o = (unsigned char)((this_sum * 4 + 7) >> 4);
        return out;
    }
    if (hs == 1 && vs == 2)
    {
        const uint32_t iy = y / 2;
        const unsigned char *in0 = sample_row(c, iy);
        const unsigned char *in1 = sample_row(c, y & 1 ? iy + 1 : iy ? iy - 1 : 0);
        const unsigned bias = y & 1 ? 2 : 1;
        for (uint32_t x = 0; x < w; ++x)
        {
            out[x] = (unsigned char)((in0[x] * 3u + in1[x] + bias) >> 2);
        }
        return out;
    }
    const unsigned char *in = sample_row(c, y / vs);
    for (uint32_t x = 0; x < w * hs; ++x)
    {
        out[x] = in[x / hs];
    }
    return out;
}

static unsigned char clamp(int32_t v)
{
    return v < 0 ? 0 : v > 255 ? 255 : (unsigned char)v;
}

/* libjpeg's YCbCr to RGB (jdcolor.c), in its fixed point. */
static void ycc_rgb(unsigned y, unsigned cb, unsigned cr, unsigned char rgb[3])
{
    const int32_t x_cb = (int32_t)cb - 128;
    const int32_t x_cr = (int32_t)cr - 128;
    const int32_t r = (int32_t)shift_right((int64_t)91881 * x_cr + 32768, 16);
    const int32_t b = (int32_t)shift_right((int64_t)116130 * x_cb + 32768, 16);
    const int32_t g =
        (int32_t)shift_right((int64_t)-22554 * x_cb + 32768 + (int64_t)-46802 * x_cr, 16);
    rgb[0] = clamp((int32_t)y + r);
    rgb[1] = clamp((int32_t)y + g);
    rgb[2] = clamp((int32_t)y + b);
}

static litryn_result convert(decoder *d, unsigned char **rgba)
{
    const frame_info *f = &d->frame;
    const litryn_jpeg_header *h = d->header;
    size_t row_bytes = 0;
    for (unsigned i = 0; i < f->count; ++i)
    {
        const size_t w = (size_t)d->c[i].dw * (f->hmax / d->c[i].h);
        row_bytes = w > row_bytes ? w : row_bytes;
    }
    unsigned char *rows = NULL;
    TRY(take(d, row_bytes * f->count, (void **)&rows));
    const size_t pixels = (size_t)f->width * f->height;
    unsigned char *out = NULL;
    const litryn_result r = take(d, pixels * 4, (void **)&out);
    if (r != LITRYN_OK)
    {
        give(d, rows, row_bytes * f->count);
        return r;
    }
    for (uint32_t y = 0; y < f->height; ++y)
    {
        const unsigned char *s[4];
        for (unsigned i = 0; i < f->count; ++i)
        {
            s[i] = upsampled(d, &d->c[i], y, rows + i * row_bytes);
        }
        unsigned char *o = out + (size_t)y * f->width * 4;
        for (uint32_t x = 0; x < f->width; ++x, o += 4)
        {
            o[3] = 255;
            switch (h->colour)
            {
                case LITRYN_JPEG_GREY:
                    o[0] = o[1] = o[2] = s[0][x];
                    break;
                case LITRYN_JPEG_RGB:
                    o[0] = s[0][x];
                    o[1] = s[1][x];
                    o[2] = s[2][x];
                    break;
                case LITRYN_JPEG_YCBCR:
                    ycc_rgb(s[0][x], s[1][x], s[2][x], o);
                    break;
                case LITRYN_JPEG_CMYK:
                case LITRYN_JPEG_YCCK:
                {
                    unsigned char stored[3];
                    if (h->colour == LITRYN_JPEG_YCCK)
                    {
                        /* libjpeg's YCCK to CMYK: each of C, M and Y is 255 less a channel. */
                        const int32_t x_cb = (int32_t)s[1][x] - 128;
                        const int32_t x_cr = (int32_t)s[2][x] - 128;
                        const int32_t yy = s[0][x];
                        stored[0] = clamp(
                            255 - (yy + (int32_t)shift_right((int64_t)91881 * x_cr + 32768, 16)));
                        stored[1] =
                            clamp(255 - (yy + (int32_t)shift_right((int64_t)-22554 * x_cb + 32768 +
                                                                       (int64_t)-46802 * x_cr,
                                                                   16)));
                        stored[2] = clamp(
                            255 - (yy + (int32_t)shift_right((int64_t)116130 * x_cb + 32768, 16)));
                    }
                    else
                    {
                        stored[0] = s[0][x];
                        stored[1] = s[1][x];
                        stored[2] = s[2][x];
                    }
                    /* Light is the stored value for Adobe's inverted samples, 255 less it else. */
                    const unsigned k = h->adobe ? s[3][x] : 255u - s[3][x];
                    for (unsigned ch = 0; ch < 3; ++ch)
                    {
                        const unsigned light = h->adobe ? stored[ch] : 255u - stored[ch];
                        o[ch] = (unsigned char)((light * k + 127) / 255);
                    }
                    break;
                }
            }
        }
    }
    give(d, rows, row_bytes * f->count);
    *rgba = out;
    return LITRYN_OK;
}

static void release(decoder *d)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        give(d, d->c[i].coefs, d->c[i].coef_bytes);
        give(d, d->c[i].plane, d->c[i].plane_bytes);
        d->c[i].coefs = NULL;
        d->c[i].plane = NULL;
    }
}

static litryn_result run(decoder *d, unsigned char **rgba)
{
    bool framed = false;
    bool scanned = false;
    segment s;
    d->at = 2;
    while (next_segment(d->p, d->n, &d->at, &s))
    {
        const unsigned m = s.marker;
        if (m == 0xDB)
        {
            TRY(define_quant(d, &s));
        }
        else if (m == 0xC4)
        {
            TRY(define_huffman(d, &s));
        }
        else if (m == 0xDD)
        {
            if (s.length != 2)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            d->restart = be16(s.payload);
        }
        else if (m == 0xC0 || m == 0xC1 || m == 0xC2)
        {
            if (framed)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            TRY(read_frame(&s, &d->frame, &d->refusal));
            d->progressive = m == 0xC2;
            framed = true;
            TRY(start_frame(d));
        }
        else if (m == 0xDA)
        {
            if (!framed)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            TRY(scan(d, &s));
            scanned = true;
        }
        else if (m == 0xD9)
        {
            if (!scanned)
            {
                REFUSE(d, LITRYN_JPEG_MALFORMED);
            }
            /* Bytes after EOI (a camera's trailer, a second picture) are the file's, not the
             * image's: the image is the bytes through EOI. */
            d->header->length = d->at;
            if (d->progressive)
            {
                TRY(finish_progressive(d));
            }
            else
            {
                for (unsigned i = 0; i < d->frame.count; ++i)
                {
                    if (!d->c[i].scanned)
                    {
                        REFUSE(d, LITRYN_JPEG_MALFORMED);
                    }
                }
            }
            return d->check ? LITRYN_OK : convert(d, rgba);
        }
        else if (coding_marker(m))
        {
            REFUSE(d, LITRYN_JPEG_CODING);
        }
        else if (!((m >= 0xE0 && m <= 0xEF) || m == 0xFE))
        {
            REFUSE(d, LITRYN_JPEG_MALFORMED);
        }
        else if (scanned && m == 0xE2 && s.length >= 12 && !memcmp(s.payload, "ICC_PROFILE\0", 12))
        {
            /* A profile part after the first scan, which the header (read to the first scan)
             * never judged: readers that stop there would not see it either. */
            REFUSE(d, LITRYN_JPEG_PROFILE);
        }
    }
    REFUSE(d, ends_early(d->p, d->n, d->at) ? LITRYN_JPEG_TRUNCATED : LITRYN_JPEG_MALFORMED);
}

litryn_result litryn_jpeg_decode(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, size_t memory_bytes, litryn_jpeg_header *header,
                                 unsigned char **rgba, size_t *peak)
{
    if (!litryn_allocator_is_valid(allocator) || !bytes || !header || !peak)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    unsigned char *unused = NULL;
    const bool check = !rgba;
    rgba = rgba ? rgba : &unused;
    *rgba = NULL;
    *peak = 0;
    TRY(litryn_jpeg_header_read(bytes, count, header));
    /* The decoder itself counts against the bound, as everything it holds does. */
    if (sizeof(decoder) > memory_bytes)
    {
        return refuse(&header->refusal, LITRYN_JPEG_LIMIT);
    }
    decoder *d = NULL;
    TRY(litryn_allocate(allocator, sizeof(*d), _Alignof(decoder), (void **)&d));
    *d = (decoder){.allocator = allocator,
                   .budget = memory_bytes,
                   .live = sizeof(*d),
                   .peak = sizeof(*d),
                   .p = bytes,
                   .n = count,
                   .header = header,
                   .check = check};
    const litryn_result r = run(d, rgba);
    release(d);
    if (r != LITRYN_OK)
    {
        if (*rgba)
        {
            give(d, *rgba, (size_t)header->width * header->height * 4);
            *rgba = NULL;
        }
        header->refusal = d->refusal != LITRYN_JPEG_ADMITTED ? d->refusal
                          : r == LITRYN_ERROR_OUT_OF_MEMORY  ? LITRYN_JPEG_ADMITTED
                                                             : LITRYN_JPEG_MALFORMED;
        /* Entropy data or a marker cut off by the end of the bytes: the data ends early. */
        if (header->refusal == LITRYN_JPEG_MALFORMED &&
            (d->at >= count || ends_early(bytes, count, d->at)))
        {
            header->refusal = LITRYN_JPEG_TRUNCATED;
        }
    }
    *peak = d->peak;
    litryn_deallocate(allocator, d, sizeof(*d), _Alignof(decoder));
    return r;
}
