#include "tiff.h"

#include "pdf.h"

#include <string.h>

/* Field types (TIFF 6.0 section 2): BYTE, ASCII, SHORT, LONG, RATIONAL, SBYTE, UNDEFINED, SSHORT,
 * SLONG, SRATIONAL, FLOAT, DOUBLE, IFD; others are skipped unread. */
static const unsigned char type_size[14] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};

enum
{
    TAG_WIDTH = 256,
    TAG_HEIGHT = 257,
    TAG_BITS = 258,
    TAG_COMPRESSION = 259,
    TAG_PHOTOMETRIC = 262,
    TAG_FILL_ORDER = 266,
    TAG_STRIP_OFFSETS = 273,
    TAG_SAMPLES = 277,
    TAG_ROWS_PER_STRIP = 278,
    TAG_STRIP_COUNTS = 279,
    TAG_PLANAR = 284,
    TAG_PREDICTOR = 317,
    TAG_TILE_WIDTH = 322,
    TAG_TILE_LENGTH = 323,
    TAG_TILE_OFFSETS = 324,
    TAG_TILE_COUNTS = 325,
    TAG_INK_SET = 332,
    TAG_EXTRA_SAMPLES = 338,
    TAG_SAMPLE_FORMAT = 339,
    TAG_ICC = 34675
};

typedef struct reader
{
    const unsigned char *p;
    size_t n;
    bool little;
    size_t extent;
    bool truncated, malformed;
} reader;

static unsigned u16(const reader *r, size_t at)
{
    const unsigned char *q = r->p + at;
    return r->little ? (unsigned)q[0] | (unsigned)q[1] << 8 : (unsigned)q[0] << 8 | q[1];
}

static uint32_t u32(const reader *r, size_t at)
{
    const unsigned char *q = r->p + at;
    return r->little
               ? (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24
               : (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3];
}

/* Bytes [at, at + length) are read: past the end they are truncated. */
static bool reach(reader *r, size_t at, size_t length)
{
    if (at > r->n || length > r->n - at)
    {
        r->truncated = true;
        return false;
    }
    if (at + length > r->extent)
    {
        r->extent = at + length;
    }
    return true;
}

/* One IFD entry: its tag, type, count and where its values are. */
typedef struct entry
{
    bool present;
    unsigned type;
    uint32_t count;
    size_t at;
} entry;

/* An entry's values: inline in its last four bytes, or at the offset they hold. */
static bool values(reader *r, entry *e, size_t field)
{
    if (e->type == 0 || e->type > 13)
    {
        r->malformed = true;
        return false;
    }
    const uint64_t bytes = (uint64_t)type_size[e->type] * e->count;
    if (bytes <= 4)
    {
        e->at = field;
        return true;
    }
    const uint32_t offset = u32(r, field);
    if (bytes > SIZE_MAX || !reach(r, offset, (size_t)bytes))
    {
        return false;
    }
    e->at = offset;
    return true;
}

/* Value k of a SHORT or LONG entry. */
static uint32_t number(const reader *r, const entry *e, size_t k)
{
    return e->type == 3 ? u16(r, e->at + 2 * k) : u32(r, e->at + 4 * k);
}

static bool integral(const entry *e)
{
    return e->type == 3 || e->type == 4;
}

/* A SHORT or LONG entry with one value, or `fallback` without one. */
static uint32_t scalar(reader *r, const entry *e, uint32_t fallback)
{
    if (!e->present)
    {
        return fallback;
    }
    if (!integral(e) || e->count != 1)
    {
        r->malformed = true;
        return fallback;
    }
    return number(r, e, 0);
}

/* A per-sample SHORT entry (BitsPerSample, SampleFormat): one value or one for each sample, all
 * equal, else `uneven`; `fallback` without one. */
static uint32_t per_sample(reader *r, const entry *e, unsigned samples, uint32_t fallback,
                           bool *uneven)
{
    if (!e->present)
    {
        return fallback;
    }
    if (!integral(e) || (e->count != 1 && e->count != samples))
    {
        r->malformed = true;
        return fallback;
    }
    const uint32_t first = number(r, e, 0);
    for (size_t k = 1; k < e->count; ++k)
    {
        *uneven = *uneven || number(r, e, k) != first;
    }
    return first;
}

static uint64_t ceiling(uint64_t a, uint64_t b)
{
    return a / b + (a % b != 0);
}

bool litryn_tiff_signature(const unsigned char *bytes, size_t count)
{
    return bytes && count >= 4 &&
           ((bytes[0] == 'I' && bytes[1] == 'I' && (bytes[2] == 42 || bytes[2] == 43) &&
             bytes[3] == 0) ||
            (bytes[0] == 'M' && bytes[1] == 'M' && bytes[2] == 0 &&
             (bytes[3] == 42 || bytes[3] == 43)));
}

static litryn_result refuse(litryn_tiff_header *out, litryn_tiff_refusal why)
{
    out->refusal = why;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The decoded size of chunk `k` (each plane's chunks in rows of `across`): a tile is whole, its
 * padding included; the last strip has the rows left. */
static uint64_t chunk_bytes(const litryn_tiff_header *h, size_t k)
{
    const uint64_t pixel = (uint64_t)(h->planar ? 1 : h->samples) * (h->depth / 8);
    const size_t band = (k % ((size_t)h->across * h->down)) / h->across;
    const uint64_t top = (uint64_t)band * h->chunk_height;
    const uint64_t rows =
        h->tiled || h->height - top >= h->chunk_height ? h->chunk_height : h->height - top;
    return rows * h->chunk_width * pixel;
}

static uint32_t chunk_value(const reader *r, size_t at, bool shorts, size_t k)
{
    return shorts ? u16(r, at + 2 * k) : u32(r, at + 4 * k);
}

litryn_result litryn_tiff_header_read(const unsigned char *bytes, size_t count,
                                      litryn_tiff_header *out)
{
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_tiff_header){.refusal = LITRYN_TIFF_ADMITTED};
    if (!litryn_tiff_signature(bytes, count))
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    reader r = {.p = bytes, .n = count, .little = bytes[0] == 'I'};
    if (u16(&r, 2) == 43)
    {
        return refuse(out, LITRYN_TIFF_FORM); /* BigTIFF. */
    }
    if (!reach(&r, 0, 8))
    {
        return refuse(out, LITRYN_TIFF_TRUNCATED);
    }
    const uint32_t ifd = u32(&r, 4);
    if (ifd < 8 || !reach(&r, ifd, 2))
    {
        return refuse(out, ifd < 8 ? LITRYN_TIFF_MALFORMED : LITRYN_TIFF_TRUNCATED);
    }
    const unsigned n = u16(&r, ifd);
    if (!n)
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    /* The entries and the next IFD's offset, which a multi-page file's reader follows. */
    if (!reach(&r, (size_t)ifd + 2, (size_t)n * 12 + 4))
    {
        return refuse(out, LITRYN_TIFF_TRUNCATED);
    }
    static const unsigned tags[] = {
        TAG_WIDTH,       TAG_HEIGHT,        TAG_BITS,          TAG_COMPRESSION,    TAG_PHOTOMETRIC,
        TAG_FILL_ORDER,  TAG_STRIP_OFFSETS, TAG_SAMPLES,       TAG_ROWS_PER_STRIP, TAG_STRIP_COUNTS,
        TAG_PLANAR,      TAG_PREDICTOR,     TAG_TILE_WIDTH,    TAG_TILE_LENGTH,    TAG_TILE_OFFSETS,
        TAG_TILE_COUNTS, TAG_INK_SET,       TAG_EXTRA_SAMPLES, TAG_SAMPLE_FORMAT,  TAG_ICC};

    enum
    {
        TAGS = sizeof(tags) / sizeof(tags[0])
    };

    entry e[TAGS] = {{0}};
    size_t fields[TAGS] = {0};
    for (unsigned i = 0; i < n; ++i)
    {
        const size_t at = (size_t)ifd + 2 + (size_t)i * 12;
        const unsigned tag = u16(&r, at);
        for (size_t k = 0; k < TAGS; ++k)
        {
            if (tags[k] == tag && !e[k].present) /* The first of a repeated tag. */
            {
                e[k] = (entry){true, u16(&r, at + 2), u32(&r, at + 4), 0};
                fields[k] = at + 8;
            }
        }
    }
    entry *width = &e[0], *height = &e[1], *bits = &e[2], *compression = &e[3],
          *photometric = &e[4], *fill = &e[5], *strip_offsets = &e[6], *samples = &e[7],
          *rows = &e[8], *strip_counts = &e[9], *planar = &e[10], *predictor = &e[11],
          *tile_width = &e[12], *tile_length = &e[13], *tile_offsets = &e[14],
          *tile_counts = &e[15], *ink_set = &e[16], *extra = &e[17], *format = &e[18],
          *icc = &e[19];
    for (size_t k = 0; k < TAGS; ++k)
    {
        if (e[k].present && !values(&r, &e[k], fields[k]))
        {
            return refuse(out, r.truncated ? LITRYN_TIFF_TRUNCATED : LITRYN_TIFF_MALFORMED);
        }
    }
    litryn_tiff_header h = {.little = r.little, .refusal = LITRYN_TIFF_ADMITTED};
    /* Compression first: it says the most about a file this does not read. */
    const uint32_t coding = scalar(&r, compression, 1);
    if (coding == 6 || coding == 7)
    {
        return refuse(out, LITRYN_TIFF_JPEG);
    }
    if (coding != 1 && coding != 5 && coding != 8 && coding != 32946 && coding != 32773)
    {
        return refuse(out, r.malformed ? LITRYN_TIFF_MALFORMED : LITRYN_TIFF_COMPRESSION);
    }
    h.compression = coding == 32946 ? 8 : coding;
    h.samples = scalar(&r, samples, 1);
    const uint32_t shown = scalar(&r, photometric, UINT32_MAX);
    bool uneven = false;
    const uint32_t depth = per_sample(&r, bits, h.samples, 1, &uneven);
    const uint32_t sample_format = per_sample(&r, format, h.samples, 1, &uneven);
    const uint32_t inks = scalar(&r, ink_set, 1);
    const uint32_t fill_order = scalar(&r, fill, 1);
    const uint32_t layout = scalar(&r, planar, 1);
    const uint32_t prediction = scalar(&r, predictor, 1);
    if (r.malformed)
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    h.colours = shown <= 1 ? 1 : shown == 2 ? 3 : shown == 5 ? 4 : 0;
    if ((shown != UINT32_MAX && !h.colours) || uneven || (depth != 8 && depth != 16) ||
        sample_format != 1 || (shown == 5 && inks != 1) || fill_order == 2 || prediction == 3)
    {
        return refuse(out, LITRYN_TIFF_FORM);
    }
    h.depth = depth;
    h.min_is_white = shown == 0;
    if (shown == UINT32_MAX || h.samples < h.colours || (layout != 1 && layout != 2) ||
        (prediction != 1 && prediction != 2) || fill_order != 1)
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    h.planar = layout == 2 && h.samples > 1;
    h.predictor = h.compression == 5 || h.compression == 8 ? prediction : 1;
    if (extra->present)
    {
        if (!integral(extra) || extra->type != 3 || extra->count != h.samples - h.colours)
        {
            return refuse(out, LITRYN_TIFF_MALFORMED);
        }
        const uint32_t kind = extra->count ? number(&r, extra, 0) : 0;
        h.alpha = kind == 1 || kind == 2;
        h.associated = kind == 1;
    }
    h.width = scalar(&r, width, 0);
    h.height = scalar(&r, height, 0);
    if (r.malformed || !h.width || !h.height)
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    /* Strips or tiles, and how many of them the picture needs. */
    h.tiled = tile_width->present || tile_length->present || tile_offsets->present ||
              tile_counts->present;
    const entry *offsets = h.tiled ? tile_offsets : strip_offsets;
    const entry *counts = h.tiled ? tile_counts : strip_counts;
    if (h.tiled)
    {
        h.chunk_width = scalar(&r, tile_width, 0);
        h.chunk_height = scalar(&r, tile_length, 0);
    }
    else
    {
        const uint32_t per_strip = scalar(&r, rows, UINT32_MAX);
        h.chunk_width = h.width;
        h.chunk_height = per_strip < h.height ? per_strip : h.height;
    }
    if (r.malformed || !h.chunk_width || !h.chunk_height || !offsets->present || !counts->present ||
        !integral(offsets) || !integral(counts))
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    h.across = (uint32_t)ceiling(h.width, h.chunk_width);
    h.down = (uint32_t)ceiling(h.height, h.chunk_height);
    const uint64_t chunks = (uint64_t)h.across * h.down * (h.planar ? h.samples : 1);
    /* A row of a band, every sample as stored, fits in memory's arithmetic. */
    const uint64_t band_row = (uint64_t)h.across * h.chunk_width * h.samples * (h.depth / 8);
    if (chunks != offsets->count || chunks != counts->count || band_row > SIZE_MAX / h.chunk_height)
    {
        return refuse(out, LITRYN_TIFF_MALFORMED);
    }
    h.chunks = (size_t)chunks;
    h.offsets = offsets->at;
    h.counts = counts->at;
    h.offsets_short = offsets->type == 3;
    h.counts_short = counts->type == 3;
    bool damaged = false;
    for (size_t k = 0; k < h.chunks; ++k)
    {
        const uint32_t at = chunk_value(&r, h.offsets, h.offsets_short, k);
        const uint32_t length = chunk_value(&r, h.counts, h.counts_short, k);
        if (!reach(&r, at, length))
        {
            return refuse(out, LITRYN_TIFF_TRUNCATED);
        }
        const uint64_t need = chunk_bytes(&h, k);
        /* The most each compression makes of `length` bytes. */
        const uint64_t most = h.compression == 1       ? length
                              : h.compression == 32773 ? (uint64_t)length * 128
                              : h.compression == 5     ? ((uint64_t)length * 8 / 9 + 1) * 4096
                                                       : (uint64_t)length * 1032 + 1032;
        damaged = damaged || !length || need > most;
        if (h.compression == 5 && length >= 2 && bytes[at] == 0 && (bytes[at + 1] & 1))
        {
            /* Old-style LZW (pre-6.0, least significant bit first): another compression. */
            return refuse(out, LITRYN_TIFF_COMPRESSION);
        }
    }
    if (icc->present)
    {
        if (icc->type != 7 && icc->type != 1)
        {
            return refuse(out, LITRYN_TIFF_MALFORMED);
        }
        h.profile = icc->at;
        h.profile_length = icc->count;
    }
    if (damaged)
    {
        return refuse(out, LITRYN_TIFF_DAMAGED);
    }
    h.orientation = litryn_exif_orientation(bytes, count);
    if (!litryn_exif_resolution(bytes, count, &h.resolution))
    {
        h.resolution = (litryn_image_resolution){0};
    }
    h.extent = r.extent;
    *out = h;
    return LITRYN_OK;
}

size_t litryn_tiff_row_bytes(const litryn_tiff_header *h)
{
    return (size_t)h->width * (h->colours + h->alpha) * (h->depth / 8);
}

/* LZW as TIFF 6.0 section 13 has it: codes most significant bit first, 9 to 12 bits, a code
 * wider one code early (as every writer does), 256 clearing the table and 257 ending. */
typedef struct lzw
{
    uint16_t prefix[4096];
    uint16_t length[4096];
    unsigned char suffix[4096], first[4096];
} lzw;

static bool lzw_decode(lzw *t, const unsigned char *in, size_t count, unsigned char *out,
                       size_t need)
{
    for (unsigned c = 0; c < 256; ++c)
    {
        t->prefix[c] = 0;
        t->length[c] = 1;
        t->suffix[c] = (unsigned char)c;
        t->first[c] = (unsigned char)c;
    }
    size_t bit = 0;
    size_t written = 0;
    unsigned width = 9;
    unsigned next = 258;
    unsigned old = 4096; /* None: after a clear. */
    while (written < need)
    {
        if (bit + width > count * 8)
        {
            return false; /* The data ends before the rows do. */
        }
        unsigned code = 0;
        for (unsigned k = 0; k < width; ++k, ++bit)
        {
            code = code << 1 | (((unsigned)in[bit >> 3] >> (7 - (bit & 7))) & 1u);
        }
        if (code == 256)
        {
            width = 9;
            next = 258;
            old = 4096;
            continue;
        }
        if (code == 257)
        {
            return false;
        }
        if (old == 4096)
        {
            if (code > 255)
            {
                return false;
            }
            out[written++] = (unsigned char)code;
            old = code;
            continue;
        }
        if (code > next || (code == next && next == 4096))
        {
            return false;
        }
        /* The string `code` names, or for the code being made, old's then old's first byte. */
        const unsigned shown = code < next ? code : old;
        const unsigned char head = t->first[shown];
        if (next < 4096)
        {
            t->prefix[next] = (uint16_t)old;
            t->length[next] = (uint16_t)(t->length[old] + 1);
            t->suffix[next] = code < next ? head : t->first[old];
            t->first[next] = t->first[old];
            ++next;
        }
        const unsigned string = code;
        size_t length = t->length[string];
        /* Written back to front; what passes the rows is not the image's. */
        size_t end = written + length;
        unsigned walk = string;
        while (length)
        {
            --length;
            if (written + length < need)
            {
                out[written + length] = t->suffix[walk];
            }
            walk = t->prefix[walk];
        }
        written = end < need ? end : need;
        old = code;
        if (next + 1 >= (1u << width) && width < 12)
        {
            ++width;
        }
    }
    return true;
}

/* PackBits: a count byte n, then n + 1 bytes as they are (n up to 127), or one byte 1 - n times
 * (n from -127 to -1); -128 is nothing. */
static bool packbits_decode(const unsigned char *in, size_t count, unsigned char *out, size_t need)
{
    size_t at = 0;
    size_t written = 0;
    while (written < need)
    {
        if (at >= count)
        {
            return false;
        }
        const int n = (signed char)in[at++];
        if (n >= 0)
        {
            const size_t take = (size_t)n + 1;
            if (take > count - at || take > need - written)
            {
                return false;
            }
            memcpy(out + written, in + at, take);
            at += take;
            written += take;
        }
        else if (n != -128)
        {
            const size_t take = (size_t)(1 - n);
            if (at >= count || take > need - written)
            {
                return false;
            }
            memset(out + written, in[at++], take);
            written += take;
        }
    }
    return true;
}

typedef struct decoder
{
    litryn_allocator allocator;
    size_t memory, live, peak;
    lzw *table;
} decoder;

static litryn_result take(decoder *d, size_t size, void **out)
{
    if (size > d->memory || d->live > d->memory - size)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const litryn_result r = litryn_allocate(d->allocator, size, _Alignof(max_align_t), out);
    if (r == LITRYN_OK)
    {
        d->live += size;
        d->peak = d->live > d->peak ? d->live : d->peak;
    }
    return r;
}

static void give(decoder *d, void *memory, size_t size)
{
    if (memory)
    {
        litryn_deallocate(d->allocator, memory, size, _Alignof(max_align_t));
        d->live -= size;
    }
}

/* Chunk `k`'s data decoded into out[0, need): its compression, then its prediction undone, row by
 * row of `columns` pixels of `stride` samples. */
static litryn_result chunk_decode(decoder *d, const unsigned char *bytes,
                                  const litryn_tiff_header *h, size_t k, unsigned char *out,
                                  size_t need)
{
    const reader r = {.p = bytes, .little = h->little};
    const size_t at = chunk_value(&r, h->offsets, h->offsets_short, k);
    const size_t count = chunk_value(&r, h->counts, h->counts_short, k);
    const unsigned char *in = bytes + at;
    bool ok = true;
    if (h->compression == 1)
    {
        memcpy(out, in, need);
    }
    else if (h->compression == 32773)
    {
        ok = packbits_decode(in, count, out, need);
    }
    else if (h->compression == 5)
    {
        if (!d->table)
        {
            void *table = NULL;
            const litryn_result r2 = take(d, sizeof(lzw), &table);
            if (r2 != LITRYN_OK)
            {
                return r2;
            }
            d->table = table;
        }
        ok = lzw_decode(d->table, in, count, out, need);
    }
    else
    {
        size_t written = 0;
        ok = litryn_pdf_inflate(in, count, out, need, &written) == LITRYN_OK && written == need;
    }
    if (!ok)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (h->predictor == 2)
    {
        const size_t stride = h->planar ? 1 : h->samples;
        const size_t row = (size_t)h->chunk_width * stride;
        const size_t size = h->depth / 8;
        for (size_t start = 0; start + row * size <= need; start += row * size)
        {
            unsigned char *line = out + start;
            for (size_t i = stride; i < row; ++i)
            {
                if (size == 1)
                {
                    line[i] = (unsigned char)(line[i] + line[i - stride]);
                    continue;
                }
                unsigned char *q = line + 2 * i;
                const unsigned char *p = line + 2 * (i - stride);
                const unsigned v =
                    h->little ? (unsigned)(q[0] | q[1] << 8) + (unsigned)(p[0] | p[1] << 8)
                              : (unsigned)(q[0] << 8 | q[1]) + (unsigned)(p[0] << 8 | p[1]);
                q[h->little ? 0 : 1] = (unsigned char)(v & 255);
                q[h->little ? 1 : 0] = (unsigned char)((v >> 8) & 255);
            }
        }
    }
    return LITRYN_OK;
}

static unsigned sample_at(const unsigned char *p, unsigned size, bool little)
{
    return size == 1 ? p[0] : little ? (unsigned)(p[0] | p[1] << 8) : (unsigned)(p[0] << 8 | p[1]);
}

/* One band row as shown samples: colours, then alpha straightened. */
static void shown_row(const litryn_tiff_header *h, const unsigned char *band, unsigned char *out)
{
    const unsigned size = h->depth / 8;
    const unsigned full = size == 1 ? 255u : 65535u;
    const unsigned shown = h->colours + h->alpha;
    for (size_t x = 0; x < h->width; ++x)
    {
        const unsigned char *p = band + x * h->samples * size;
        unsigned char *o = out + x * shown * size;
        const unsigned alpha = h->alpha ? sample_at(p + h->colours * size, size, h->little) : full;
        for (unsigned c = 0; c < shown; ++c)
        {
            unsigned v = sample_at(p + c * size, size, h->little);
            if (c < h->colours && h->min_is_white)
            {
                v = full - v;
            }
            if (c < h->colours && h->associated)
            {
                const uint64_t straight = alpha ? ((uint64_t)v * full + alpha / 2) / alpha : 0;
                v = straight > full ? full : (unsigned)straight;
            }
            if (size == 1)
            {
                o[c] = (unsigned char)v;
            }
            else
            {
                o[2 * c] = (unsigned char)(v >> 8);
                o[2 * c + 1] = (unsigned char)(v & 255);
            }
        }
    }
}

litryn_result litryn_tiff_decode(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, const litryn_tiff_header *h, size_t memory_bytes,
                                 litryn_tiff_row_fn row, void *user, size_t *peak,
                                 litryn_tiff_refusal *why)
{
    litryn_tiff_refusal ignored;
    why = why ? why : &ignored;
    *why = LITRYN_TIFF_ADMITTED;
    if (!litryn_allocator_is_valid(allocator) || !bytes || !h || !row || !peak ||
        h->refusal != LITRYN_TIFF_ADMITTED || h->extent > count || !h->chunks)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    decoder d = {.allocator = allocator, .memory = memory_bytes};
    const size_t size = h->depth / 8;
    /* Every stored sample of a band of chunk rows, the full width of its chunks across. */
    const size_t band_width = (size_t)h->across * h->chunk_width;
    const size_t band_row = band_width * h->samples * size;
    const size_t band_bytes = band_row * h->chunk_height;
    /* A strip of every sample is its band: decoded in place. Otherwise one chunk at a time. */
    const bool in_place = !h->tiled && !h->planar;
    const size_t chunk_row = (size_t)h->chunk_width * (h->planar ? 1 : h->samples) * size;
    const size_t chunk_size = chunk_row * h->chunk_height;
    const size_t out_bytes = litryn_tiff_row_bytes(h);
    unsigned char *band = NULL, *chunk = NULL, *out = NULL;
    litryn_result r = take(&d, band_bytes, (void **)&band);
    r = r == LITRYN_OK && !in_place ? take(&d, chunk_size, (void **)&chunk) : r;
    r = r == LITRYN_OK ? take(&d, out_bytes, (void **)&out) : r;
    const size_t planes = h->planar ? h->samples : 1;
    for (uint32_t b = 0; r == LITRYN_OK && b < h->down; ++b)
    {
        const uint32_t top = b * h->chunk_height;
        const uint32_t rows = h->height - top < h->chunk_height ? h->height - top : h->chunk_height;
        for (size_t p = 0; r == LITRYN_OK && p < planes; ++p)
        {
            for (uint32_t a = 0; r == LITRYN_OK && a < h->across; ++a)
            {
                const size_t k = (p * h->down + b) * h->across + a;
                const size_t need = (size_t)chunk_bytes(h, k);
                r = chunk_decode(&d, bytes, h, k, in_place ? band : chunk, need);
                *why = r == LITRYN_ERROR_INVALID_ARGUMENT ? LITRYN_TIFF_DAMAGED : *why;
                if (r != LITRYN_OK || in_place)
                {
                    continue;
                }
                /* Its rows into the band: a tile's columns within the picture, a plane's samples
                 * at their place in each pixel. */
                const size_t left = (size_t)a * h->chunk_width;
                const size_t columns =
                    h->width - left < h->chunk_width ? h->width - left : h->chunk_width;
                for (uint32_t y = 0; y < rows; ++y)
                {
                    const unsigned char *from = chunk + (size_t)y * chunk_row;
                    unsigned char *to = band + (size_t)y * band_row + left * h->samples * size;
                    if (!h->planar)
                    {
                        memcpy(to, from, columns * h->samples * size);
                        continue;
                    }
                    for (size_t x = 0; x < columns; ++x)
                    {
                        memcpy(to + (x * h->samples + p) * size, from + x * size, size);
                    }
                }
            }
        }
        for (uint32_t y = 0; r == LITRYN_OK && y < rows; ++y)
        {
            shown_row(h, band + (size_t)y * band_row, out);
            r = row(user, top + y, out);
        }
    }
    *why = r == LITRYN_ERROR_LIMIT && *why == LITRYN_TIFF_ADMITTED ? LITRYN_TIFF_LIMIT : *why;
    give(&d, out, out_bytes);
    give(&d, chunk, in_place ? 0 : chunk_size);
    give(&d, band, band_bytes);
    give(&d, d.table, sizeof(lzw));
    *peak = d.peak;
    return r;
}

void litryn_tiff_rgba(const litryn_tiff_header *h, const unsigned char *samples,
                      unsigned char *rgba)
{
    const unsigned size = h->depth / 8;
    const unsigned shown = h->colours + h->alpha;
    for (size_t x = 0; x < h->width; ++x)
    {
        const unsigned char *p = samples + x * shown * size;
        unsigned v[5];
        for (unsigned c = 0; c < shown; ++c)
        {
            v[c] = size == 1 ? p[c]
                             : ((unsigned)(p[2 * c] << 8 | p[2 * c + 1]) * 255u + 32767u) / 65535u;
        }
        unsigned char *o = rgba + x * 4;
        if (h->colours == 4)
        {
            const unsigned k = 255u - v[3];
            for (unsigned c = 0; c < 3; ++c)
            {
                o[c] = (unsigned char)(((255u - v[c]) * k + 127u) / 255u);
            }
        }
        else
        {
            for (unsigned c = 0; c < 3; ++c)
            {
                o[c] = (unsigned char)v[h->colours == 1 ? 0 : c];
            }
        }
        o[3] = h->alpha ? (unsigned char)v[h->colours] : 255u;
    }
}
