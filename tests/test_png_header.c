#include "image_colour.h"
#include "png_header.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Header-only PNG bytes, chunk by chunk; CRCs are zero, which the header reader never reads. */
typedef struct specimen
{
    unsigned char bytes[1024];
    size_t size;
} specimen;

static void put32(unsigned char *p, uint32_t n)
{
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static void chunk(specimen *s, const char *type, const unsigned char *data, uint32_t count)
{
    put32(s->bytes + s->size, count);
    memcpy(s->bytes + s->size + 4, type, 4);
    if (count)
    {
        memcpy(s->bytes + s->size + 8, data, count);
    }
    memset(s->bytes + s->size + 8 + count, 0, 4);
    s->size += count + 12;
}

static specimen start(uint32_t width, uint32_t height)
{
    specimen s = {.bytes = {137, 80, 78, 71, 13, 10, 26, 10}, .size = 8};
    unsigned char ihdr[13] = {0};
    put32(ihdr, width);
    put32(ihdr + 4, height);
    ihdr[8] = 8;
    ihdr[9] = 6;
    chunk(&s, "IHDR", ihdr, sizeof(ihdr));
    return s;
}

static void physical(specimen *s, uint32_t x, uint32_t y, unsigned char unit)
{
    unsigned char p[9];
    put32(p, x);
    put32(p + 4, y);
    p[8] = unit;
    chunk(s, "pHYs", p, sizeof(p));
}

static void data(specimen *s)
{
    static const unsigned char z[2] = {0x78, 0x01};
    chunk(s, "IDAT", z, sizeof(z));
    chunk(s, "IEND", NULL, 0);
}

static bool refuses(const specimen *s)
{
    litryn_png_header out = {.width = 7};
    CHECK(litryn_png_header_read(s->bytes, s->size, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(out.width == 7 && !out.resolution);
    return true;
}

/* A zlib stream of `count` bytes in stored blocks, as an iCCP holds a profile; its length. */
static size_t stored(const unsigned char *in, size_t count, unsigned char *out)
{
    size_t n = 0;
    out[n++] = 0x78;
    out[n++] = 0x01;
    size_t at = 0;
    do
    {
        const size_t block = count - at < 65535 ? count - at : 65535;
        out[n++] = at + block == count;
        out[n++] = (unsigned char)block;
        out[n++] = (unsigned char)(block >> 8);
        out[n++] = (unsigned char)~block;
        out[n++] = (unsigned char)(~block >> 8);
        memcpy(out + n, in + at, block);
        n += block;
        at += block;
    } while (at < count);
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < count; ++i)
    {
        a = (a + in[i]) % 65521;
        b = (b + a) % 65521;
    }
    put32(out + n, (b << 16) | a);
    return n + 4;
}

/* A matrix/TRC display profile: `space` RGB (colorants, one curve) or GRAY (one curve), a
 * parametric sRGB curve or a gamma, version 2.1, its size in its header. */
static size_t icc_profile(const char *space, const int32_t colorants[3][3], bool srgb_curve,
                          unsigned char *p)
{
    const bool grey = !memcmp(space, "GRAY", 4);
    memset(p, 0, 512);
    const unsigned tags = grey ? 1 : 6;
    size_t at = 132 + 12 * (size_t)tags;
    put32(p + 8, 0x02100000u);
    memcpy(p + 12, "mntr", 4);
    memcpy(p + 16, space, 4);
    memcpy(p + 20, "XYZ ", 4);
    memcpy(p + 36, "acsp", 4);
    put32(p + 128, tags);
    static const char *const names[3] = {"rXYZ", "gXYZ", "bXYZ"};
    for (size_t c = 0; !grey && c < 3; ++c)
    {
        memcpy(p + 132 + 12 * c, names[c], 4);
        put32(p + 136 + 12 * c, (uint32_t)at);
        put32(p + 140 + 12 * c, 20);
        memcpy(p + at, "XYZ ", 4);
        for (size_t axis = 0; axis < 3; ++axis)
        {
            put32(p + at + 8 + 4 * axis, (uint32_t)colorants[c][axis]);
        }
        at += 20;
    }
    const size_t trc = at;
    static const int32_t srgb[5] = {157286, 62119, 3417, 5072, 2651};
    memcpy(p + at, "para", 4);
    p[at + 9] = srgb_curve ? 3 : 0;
    for (size_t i = 0; i < (srgb_curve ? 5u : 1u); ++i)
    {
        put32(p + at + 12 + 4 * i, srgb_curve ? (uint32_t)srgb[i] : 65536u);
    }
    at += 32;
    static const char *const curves[3] = {"rTRC", "gTRC", "bTRC"};
    for (size_t c = 0; c < (grey ? 1u : 3u); ++c)
    {
        const size_t entry = 132 + 12 * (grey ? 0 : 3 + c);
        memcpy(p + entry, grey ? "kTRC" : curves[c], 4);
        put32(p + entry + 4, (uint32_t)trc);
        put32(p + entry + 8, 32);
    }
    put32(p, (uint32_t)at);
    return at;
}

/* An allocator that fails its `fail`th request (zero: none), counting what stays live. */
typedef struct failing
{
    size_t attempts, fail, live;
} failing;

static void *failing_allocate(void *user, size_t size, size_t alignment)
{
    failing *f = user;
    (void)alignment;
    if (++f->attempts == f->fail)
    {
        return NULL;
    }
    void *p = malloc(size);
    f->live += p != NULL;
    return p;
}

static void failing_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    failing *f = user;
    (void)size;
    (void)alignment;
    f->live -= memory != NULL;
    free(memory);
}

/* An 8-bit PNG of colour type `type` (2 RGB, 0 grey) with `extra` chunks before the data. */
typedef struct extra
{
    const char *type;
    const unsigned char *data;
    uint32_t length;
} extra;

static specimen coloured(unsigned type, const extra *chunks, size_t count)
{
    specimen s = start(3, 2);
    s.bytes[8 + 8 + 9] = (unsigned char)type;
    for (size_t k = 0; k < count; ++k)
    {
        chunk(&s, chunks[k].type, chunks[k].data, chunks[k].length);
    }
    data(&s);
    return s;
}

static bool near(double value, double expected)
{
    return value > expected - 1e-4 && value < expected + 1e-4;
}

/* What a PNG's colour chunks make (image_colour.h): device samples untagged, sRGB by a chunk, a
 * profile or a gAMA near 1/2.2 alone; an ICC profile carried; gAMA calibrated; cHRM alone read
 * for nothing; the refusals; and a failed allocation leaving nothing. */
static bool colours(void)
{
    static const int32_t srgb_colorants[3][3] = {
        {28578, 14581, 912}, {25235, 46981, 6362}, {9375, 3972, 46799}};
    static const int32_t swapped[3][3] = {
        {25235, 46981, 6362}, {28578, 14581, 912}, {9375, 3972, 46799}};
    unsigned char profile[512];
    unsigned char packed[3][600];
    size_t sizes[3];
    /* 0: sRGB by its colorimetry; 1: red and green swapped; 2: grey, gamma 1. */
    for (size_t k = 0; k < 3; ++k)
    {
        const size_t n =
            icc_profile(k == 2 ? "GRAY" : "RGB ", k ? swapped : srgb_colorants, k == 0, profile);
        memcpy(packed[k], "name\0\0", 6);
        sizes[k] = 6 + stored(profile, n, packed[k] + 6);
    }
    const size_t profile_size = icc_profile("RGB ", swapped, false, profile);
    static const unsigned char srgb[1] = {0};
    unsigned char gamma[4];
    unsigned char chrm[32];
    static const uint32_t rec709[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
    for (size_t k = 0; k < 8; ++k)
    {
        put32(chrm + 4 * k, rec709[k]);
    }
    litryn_image_colour c;
    litryn_image_colour_refusal why;
    const litryn_allocator system = litryn_allocator_system();
    specimen s = coloured(2, NULL, 0);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_DEVICE && !c.srgb && c.components == 3 && c.orientation == 1);
    s = coloured(2, (const extra[]){{"sRGB", srgb, 1}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_DEVICE && c.srgb);
    s = coloured(2, (const extra[]){{"iCCP", packed[0], (uint32_t)sizes[0]}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_DEVICE && c.srgb);
    /* Another profile is carried as its zlib stream, which an sRGB chunk does not override. */
    for (unsigned with = 0; with < 2; ++with)
    {
        const extra chunks[2] = {{"sRGB", srgb, 1}, {"iCCP", packed[1], (uint32_t)sizes[1]}};
        s = coloured(2, chunks + !with, 1 + with);
        CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
              c.space == LITRYN_IMAGE_ICC && c.components == 3 && c.deflated &&
              c.profile_bytes == profile_size && c.length == sizes[1] - 6 &&
              !memcmp(s.bytes + c.offset, packed[1] + 6, c.length));
    }
    s = coloured(0, (const extra[]){{"iCCP", packed[2], (uint32_t)sizes[2]}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_ICC && c.components == 1);
    /* A profile for other colours, or one that does not inflate to its stated size, refuses. */
    s = coloured(0, (const extra[]){{"iCCP", packed[1], (uint32_t)sizes[1]}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_IMAGE_COLOUR_PROFILE);
    s = coloured(2, (const extra[]){{"iCCP", packed[2], (uint32_t)sizes[2]}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_IMAGE_COLOUR_PROFILE);
    unsigned char broken[600];
    memcpy(broken, packed[1], sizes[1]);
    broken[sizes[1] - 1] ^= 1; /* Its Adler-32. */
    s = coloured(2, (const extra[]){{"iCCP", broken, (uint32_t)sizes[1]}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_IMAGE_COLOUR_PROFILE);
    put32(profile, (uint32_t)profile_size - 4);
    memcpy(broken, "name\0\0", 6);
    const size_t short_size = 6 + stored(profile, profile_size, broken + 6);
    s = coloured(2, (const extra[]){{"iCCP", broken, (uint32_t)short_size}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_IMAGE_COLOUR_PROFILE);
    /* Every allocation an iCCP's inflating makes, failed: out of memory, nothing left. */
    s = coloured(2, (const extra[]){{"iCCP", packed[1], (uint32_t)sizes[1]}}, 1);
    for (size_t fail = 1;; ++fail)
    {
        failing f = {.fail = fail};
        const litryn_allocator a = {&f, failing_allocate, failing_deallocate};
        const litryn_result r = litryn_image_colour_read(a, s.bytes, s.size, &c, &why);
        CHECK(f.live == 0);
        if (r == LITRYN_OK)
        {
            CHECK(fail > 1);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY);
    }

    /* gAMA alone within 5% of 1/2.2 is sRGB; outside it, its power with sRGB's primaries. */
    static const struct
    {
        uint32_t value;
        bool srgb;
    } gammas[] = {{45455, true},  {43182, true},  {47727, true},
                  {43181, false}, {47728, false}, {100000, false}};

    for (size_t k = 0; k < sizeof(gammas) / sizeof(gammas[0]); ++k)
    {
        put32(gamma, gammas[k].value);
        s = coloured(2, (const extra[]){{"gAMA", gamma, 4}}, 1);
        CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK);
        CHECK(gammas[k].srgb ? c.space == LITRYN_IMAGE_DEVICE && c.srgb
                             : c.space == LITRYN_IMAGE_CALIBRATED && c.components == 3 &&
                                   near(c.gamma, 100000.0 / gammas[k].value));
    }
    /* sRGB's primaries and D65 white: IEC 61966-2-1's matrix, red's column first. */
    CHECK(near(c.white[0], 0.950456) && near(c.white[1], 1) && near(c.white[2], 1.089058));
    static const double rec709_matrix[9] = {0.412391, 0.212639, 0.019331, 0.357584, 0.715169,
                                            0.119195, 0.180481, 0.072192, 0.950532};
    for (size_t k = 0; k < 9; ++k)
    {
        CHECK(near(c.matrix[k], rec709_matrix[k]));
    }
    /* With cHRM, even at 1/2.2, its primaries; grey takes CalGray's one component. */
    put32(gamma, 45455);
    s = coloured(2, (const extra[]){{"gAMA", gamma, 4}, {"cHRM", chrm, 32}}, 2);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_CALIBRATED && near(c.matrix[0], 0.412391));
    put32(gamma, 100000);
    s = coloured(0, (const extra[]){{"gAMA", gamma, 4}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_CALIBRATED && c.components == 1 && near(c.gamma, 1));
    /* cHRM alone is read for nothing; sRGB states the colours over gAMA. */
    s = coloured(2, (const extra[]){{"cHRM", chrm, 32}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_DEVICE && !c.srgb);
    s = coloured(2, (const extra[]){{"gAMA", gamma, 4}, {"sRGB", srgb, 1}}, 2);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) == LITRYN_OK &&
          c.space == LITRYN_IMAGE_DEVICE && c.srgb);
    /* A gamma of zero, a y of zero, primaries on one line: no colours. */
    put32(gamma, 0);
    s = coloured(2, (const extra[]){{"gAMA", gamma, 4}}, 1);
    CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_IMAGE_COLOUR_COLORIMETRY);
    put32(gamma, 45455);
    for (unsigned fault = 0; fault < 2; ++fault)
    {
        unsigned char bad[32];
        memcpy(bad, chrm, 32);
        if (fault)
        {
            put32(bad + 24, 47000); /* Blue on the line from red to green. */
            put32(bad + 28, 46500);
        }
        else
        {
            put32(bad + 12, 0); /* Red's y. */
        }
        s = coloured(2, (const extra[]){{"gAMA", gamma, 4}, {"cHRM", bad, 32}}, 2);
        CHECK(litryn_image_colour_read(system, s.bytes, s.size, &c, &why) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              why == LITRYN_IMAGE_COLOUR_COLORIMETRY);
    }
    puts("PASS PNG colours: device, sRGB, ICC carried, calibrated, refused");
    return true;
}

int main(void)
{
    litryn_png_header h;
    /* No pHYs: the size alone. */
    specimen s = start(640, 480);
    data(&s);
    CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK);
    CHECK(h.width == 640 && h.height == 480 && !h.resolution && !h.metre);
    /* Transparency: colour types 4 and 6 carry alpha, 0, 2 and 3 do not unless a tRNS says. */
    CHECK(h.transparent);
    static const unsigned char types[5] = {0, 2, 3, 4, 6};
    for (size_t k = 0; k < 5; ++k)
    {
        for (int trns = 0; trns < 2; ++trns)
        {
            s = start(4, 4);
            s.bytes[8 + 8 + 9] = types[k];
            if (trns)
            {
                static const unsigned char key[2] = {0, 0};
                chunk(&s, "tRNS", key, sizeof(key));
            }
            data(&s);
            CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK);
            CHECK(h.transparent == (trns || types[k] == 4 || types[k] == 6));
        }
    }
    s = start(640, 480);
    data(&s);
    /* Header-only: nothing past the first IDAT's header is read. */
    CHECK(litryn_png_header_read(s.bytes, s.size - 12, &h) == LITRYN_OK);
    /* pHYs in metres, and an unknown ancillary chunk before it. */
    s = start(3, 2);
    static const unsigned char text[4] = {'a', 0, 'b', 'c'};
    chunk(&s, "tEXt", text, sizeof(text));
    physical(&s, 11811, 5906, 1);
    data(&s);
    CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK);
    CHECK(h.resolution && h.metre && h.per_unit[0] == 11811 && h.per_unit[1] == 5906);
    /* Unit 0 states an aspect, not a resolution. */
    s = start(3, 2);
    physical(&s, 0, 0, 0);
    data(&s);
    CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK);
    CHECK(h.resolution && !h.metre);
    /* Wrong signature. */
    s = start(3, 2);
    data(&s);
    s.bytes[1] = 'Q';
    CHECK(refuses(&s));
    CHECK(litryn_png_header_read(NULL, 0, &h) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Truncated: in the signature, in IHDR, and before any IDAT. */
    s = start(3, 2);
    data(&s);
    for (size_t cut = 0; cut < 8 + 25 + 12; ++cut)
    {
        specimen t = s;
        t.size = cut;
        CHECK(refuses(&t));
    }
    /* Zero and huge sizes. */
    const uint32_t sides[][2] = {{0, 2}, {3, 0}, {UINT32_C(0x80000000), 2}, {3, UINT32_MAX}};
    for (size_t i = 0; i < sizeof(sides) / sizeof(sides[0]); ++i)
    {
        s = start(sides[i][0], sides[i][1]);
        data(&s);
        CHECK(refuses(&s));
    }
    s = start(UINT32_C(0x7fffffff), UINT32_C(0x7fffffff));
    data(&s);
    CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK && h.width == 0x7fffffffu);
    /* IHDR not first, or of the wrong length. */
    s = (specimen){.bytes = {137, 80, 78, 71, 13, 10, 26, 10}, .size = 8};
    physical(&s, 1, 1, 1);
    data(&s);
    CHECK(refuses(&s));
    s = start(3, 2);
    put32(s.bytes + 8, 12);
    CHECK(refuses(&s));
    /* A chunk longer than the bytes, or past the 2^31 - 1 bound: no overflow. */
    s = start(3, 2);
    data(&s);
    put32(s.bytes + 8 + 25, UINT32_MAX);
    CHECK(refuses(&s));
    put32(s.bytes + 8 + 25, UINT32_C(0x7fffffff));
    CHECK(refuses(&s));
    put32(s.bytes + 8 + 25, 15); /* One byte more than the IDAT and IEND left. */
    CHECK(refuses(&s));
    put32(s.bytes + 8 + 25, 14); /* Exactly what is left: read. */
    CHECK(litryn_png_header_read(s.bytes, s.size, &h) == LITRYN_OK);
    /* pHYs malformed: wrong length, unit 2, twice, or zero per metre. */
    s = start(3, 2);
    static const unsigned char short_phys[8] = {0};
    chunk(&s, "pHYs", short_phys, sizeof(short_phys));
    data(&s);
    CHECK(refuses(&s));
    s = start(3, 2);
    physical(&s, 1, 1, 2);
    data(&s);
    CHECK(refuses(&s));
    s = start(3, 2);
    physical(&s, 1, 1, 1);
    physical(&s, 1, 1, 1);
    data(&s);
    CHECK(refuses(&s));
    s = start(3, 2);
    physical(&s, 2835, 0, 1);
    data(&s);
    CHECK(refuses(&s));
    /* IEND before any data, or a second IHDR. */
    s = start(3, 2);
    chunk(&s, "IEND", NULL, 0);
    CHECK(refuses(&s));
    s = start(3, 2);
    memcpy(s.bytes + s.size, s.bytes + 8, 25);
    s.size += 25;
    data(&s);
    CHECK(refuses(&s));
    /* The image route's profile: each refusal its own reason, from chunk headers alone. */
    litryn_png_refusal why = LITRYN_PNG_HDR;
    s = start(3, 2);
    static const unsigned char intent[1] = {0};
    chunk(&s, "sRGB", intent, 1);
    physical(&s, 2835, 2835, 1);
    data(&s);
    CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_OK &&
          why == LITRYN_PNG_ADMITTED);
    /* Cut anywhere before IEND's end: truncated; a byte after it: damaged. */
    for (size_t cut = 1; cut < s.size; ++cut)
    {
        CHECK(litryn_png_profile_read(s.bytes, cut, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
              why == LITRYN_PNG_TRUNCATED);
    }
    specimen longer = s;
    longer.bytes[longer.size++] = 0;
    CHECK(litryn_png_profile_read(longer.bytes, longer.size, &why) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_PNG_DAMAGED);
    CHECK(litryn_png_profile_read(s.bytes, 0, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_PNG_MALFORMED);
    /* Every colour type at each depth PNG gives it, interlaced or not (a palette's PLTE first);
     * any other depth or type does not read. */
    static const unsigned char depths[7][6] = {{1, 2, 4, 8, 16}, {0}, {8, 16}, {1, 2, 4, 8},
                                               {8, 16},          {0}, {8, 16}};
    static const unsigned char palette3[9] = {0, 0, 0, 255, 255, 255, 9, 9, 9};
    for (unsigned type = 0; type < 8; ++type)
    {
        for (unsigned depth = 1; depth <= 32; depth *= 2)
        {
            bool admitted = false;
            for (size_t k = 0; type < 7 && k < 6 && depths[type][k]; ++k)
            {
                admitted = admitted || depths[type][k] == depth;
            }
            for (unsigned char interlace = 0; interlace < 2; ++interlace)
            {
                s = start(3, 2);
                s.bytes[8 + 8 + 8] = (unsigned char)depth;
                s.bytes[8 + 8 + 9] = (unsigned char)type;
                s.bytes[8 + 8 + 12] = interlace;
                if (type == 3)
                {
                    chunk(&s, "PLTE", palette3, sizeof(palette3));
                }
                data(&s);
                why = LITRYN_PNG_HDR;
                const litryn_result r = litryn_png_profile_read(s.bytes, s.size, &why);
                CHECK(admitted ? r == LITRYN_OK && why == LITRYN_PNG_ADMITTED
                               : r == LITRYN_ERROR_INVALID_ARGUMENT && why == LITRYN_PNG_MALFORMED);
            }
        }
    }
    /* Chunks that do not change how the picture looks are read for nothing, before the data and
     * after it, whatever they hold; an sRGB of any intent; gAMA and cHRM beside sRGB. */
    static const char *const nothing[] = {"tEXt", "zTXt", "iTXt", "tIME", "bKGD", "sBIT",
                                          "hIST", "sPLT", "oFFs", "pCAL", "sCAL", "sTER",
                                          "mDCV", "cLLI", "dSIG", "abCd"};
    for (size_t k = 0; k < sizeof(nothing) / sizeof(nothing[0]); ++k)
    {
        for (unsigned after = 0; after < 2; ++after)
        {
            s = start(3, 2);
            static const unsigned char z[2] = {0x78, 0x01};
            if (after)
            {
                chunk(&s, "IDAT", z, 2);
            }
            chunk(&s, nothing[k], text, sizeof(text));
            if (!after)
            {
                chunk(&s, "IDAT", z, 2);
            }
            chunk(&s, "IEND", NULL, 0);
            CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_OK);
        }
    }
    static const unsigned char perceptual[1] = {1};
    static const unsigned char gamma[4] = {0, 1, 0x86, 0xA0}; /* 100000 */
    unsigned char chromaticities[32];
    for (size_t k = 0; k < 32; ++k)
    {
        chromaticities[k] = (unsigned char)(k % 4 == 3 ? k + 1 : 0);
    }
    for (unsigned colorimetry = 0; colorimetry < 4; ++colorimetry)
    {
        /* gAMA, cHRM or both, with sRGB before or after them or without: admitted, each read as
         * written (what they make is image_colour.h's). */
        for (unsigned with = 0; with < 2; ++with)
        {
            s = start(3, 2);
            if (with && colorimetry % 2)
            {
                chunk(&s, "sRGB", perceptual, 1);
            }
            if (colorimetry & 1)
            {
                chunk(&s, "gAMA", gamma, sizeof(gamma));
            }
            if (colorimetry & 2 || !colorimetry)
            {
                chunk(&s, "cHRM", chromaticities, sizeof(chromaticities));
            }
            if (with && !(colorimetry % 2))
            {
                chunk(&s, "sRGB", intent, 1);
            }
            data(&s);
            litryn_png_look look;
            CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_OK);
            CHECK(litryn_png_look_read(s.bytes, s.size, &look) == LITRYN_OK &&
                  look.srgb == (bool)with && look.gamma_stated == (bool)(colorimetry & 1) &&
                  (!look.gamma_stated || look.gamma == 100000) &&
                  look.chromaticities == (bool)(colorimetry & 2 || !colorimetry) &&
                  (!look.chromaticities || (look.chrm[0] == 4 && look.chrm[7] == 32)) &&
                  look.colour_type == 6 && look.depth == 8 && look.orientation == 1);
        }
    }
    /* Each colour chunk once, before the data, in its own length. */
    static const char *const shaped[] = {"gAMA", "cHRM", "sRGB"};
    for (size_t k = 0; k < 3; ++k)
    {
        const unsigned char *payload = k == 0 ? gamma : k == 1 ? chromaticities : intent;
        const uint32_t length = k == 0 ? 4 : k == 1 ? 32 : 1;
        for (unsigned fault = 0; fault < 3; ++fault)
        {
            s = start(3, 2);
            chunk(&s, shaped[k], payload, fault == 0 ? length - 1 : length);
            if (fault == 1)
            {
                chunk(&s, shaped[k], payload, length);
            }
            if (fault == 2)
            {
                chunk(&s, "IDAT", chromaticities, 2);
                chunk(&s, shaped[k], payload, length);
                chunk(&s, "IEND", NULL, 0);
            }
            else
            {
                data(&s);
            }
            CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  why == LITRYN_PNG_MALFORMED);
        }
    }
    /* An iCCP: a name of 1 to 79 bytes, its NUL, method 0, then the stream, whose place the look
     * gives; otherwise, or twice, it does not read. */
    static const unsigned char profiles[5][8] = {{'s', 'R', 'G', 'B', 0, 0, 0x78, 0x9C},
                                                 {0, 0, 0x78, 0x9C, 1, 2, 3, 4},
                                                 {'s', 'R', 'G', 'B', 0, 1, 0x78, 0x9C},
                                                 {'s', 'R', 'G', 'B', 0, 0, 0x78, 0},
                                                 {'s', 'R', 'G', 'B', 'x', 'y', 'z', 'w'}};
    for (unsigned k = 0; k < 6; ++k)
    {
        s = start(3, 2);
        const size_t before = s.size;
        chunk(&s, "iCCP", profiles[k < 5 ? k : 0], k == 3 ? 7 : 8);
        if (k == 5)
        {
            chunk(&s, "iCCP", profiles[0], 8);
        }
        data(&s);
        litryn_png_look look;
        const litryn_result r = litryn_png_look_read(s.bytes, s.size, &look);
        CHECK(k == 0 ? r == LITRYN_OK && look.profile == before + 8 + 6 && look.profile_length == 2
                     : r == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    unsigned char name[90];
    memset(name, 'n', sizeof(name));
    for (uint32_t length = 79; length <= 80; ++length)
    {
        name[length] = 0;
        name[length + 1] = 0;
        name[length + 2] = 0x78;
        name[length + 3] = 0x9C;
        s = start(3, 2);
        chunk(&s, "iCCP", name, length + 4);
        data(&s);
        CHECK((litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_OK) == (length == 79));
        memset(name, 'n', sizeof(name));
    }
    /* eXIf: its orientation read, applied by output; one only. */
    static const unsigned char exif[2][26] = {
        {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0},
        {'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0}};
    for (unsigned k = 0; k < 3; ++k)
    {
        s = start(3, 2);
        chunk(&s, "eXIf", exif[k == 1], sizeof(exif[0]));
        if (k == 2)
        {
            chunk(&s, "eXIf", exif[0], sizeof(exif[0]));
        }
        data(&s);
        litryn_png_look look;
        const litryn_result r = litryn_png_look_read(s.bytes, s.size, &look);
        CHECK(k < 2 ? r == LITRYN_OK && look.orientation == (k ? 6u : 1u)
                    : r == LITRYN_ERROR_INVALID_ARGUMENT &&
                          litryn_png_profile_read(s.bytes, s.size, &why) != LITRYN_OK &&
                          why == LITRYN_PNG_MALFORMED);
    }

    /* PLTE and tRNS in their place and shape, or the file does not read. Each case: the colour
     * type, then the chunks before the data ("P" a 2-entry PLTE, "p" a 4-byte one, "g", "r", "a"
     * a tRNS of 2, 6 and 1 bytes, "A" one of 3), "D" the data, then chunks after it. */
    static const struct
    {
        unsigned char type;
        const char *chunks;
        bool admitted;
    } placed[] = {
        {3, "PD", true},   {3, "PaD", true},  {3, "D", false},   {3, "PPD", false},
        {3, "pD", false},  {3, "aPD", false}, {3, "PAD", false}, {3, "PaaD", false},
        {3, "PDa", false}, {2, "PD", true},   {2, "PrD", true},  {2, "rPD", false},
        {2, "DP", false},  {6, "PD", true},   {0, "PD", false},  {4, "PD", false},
        {0, "gD", true},   {0, "rD", false},  {2, "rD", true},   {2, "gD", false},
        {6, "gD", false},  {4, "aD", false},  {2, "rrD", false}, {0, "Dg", false},
    };

    static const unsigned char trns[3] = {0, 1, 0};
    static const unsigned char trns6[6] = {0, 1, 0, 2, 0, 3};
    for (size_t k = 0; k < sizeof(placed) / sizeof(placed[0]); ++k)
    {
        s = start(3, 2);
        s.bytes[8 + 8 + 9] = placed[k].type;
        static const unsigned char z[2] = {0x78, 0x01};
        for (const char *c = placed[k].chunks; *c; ++c)
        {
            switch (*c)
            {
                case 'P':
                    chunk(&s, "PLTE", palette3, 6);
                    break;
                case 'p':
                    chunk(&s, "PLTE", palette3, 4);
                    break;
                case 'g':
                    chunk(&s, "tRNS", trns, 2);
                    break;
                case 'r':
                    chunk(&s, "tRNS", trns6, 6);
                    break;
                case 'a':
                    chunk(&s, "tRNS", trns, 1);
                    break;
                case 'A':
                    chunk(&s, "tRNS", trns, 3);
                    break;
                default:
                    chunk(&s, "IDAT", z, 2);
                    break;
            }
        }
        chunk(&s, "IEND", NULL, 0);
        const litryn_result r = litryn_png_profile_read(s.bytes, s.size, &why);
        CHECK(placed[k].admitted
                  ? r == LITRYN_OK
                  : r == LITRYN_ERROR_INVALID_ARGUMENT && why == LITRYN_PNG_MALFORMED);
    }
    /* A palette longer than its depth gives is cut to it, as libpng cuts it: a 1-bit image's
     * 3-entry PLTE has 2 entries, so a 3-byte tRNS does not read, a 2-byte one does. */
    for (uint32_t entries = 2; entries <= 3; ++entries)
    {
        s = start(3, 2);
        s.bytes[8 + 8 + 8] = 1;
        s.bytes[8 + 8 + 9] = 3;
        chunk(&s, "PLTE", palette3, 9);
        chunk(&s, "tRNS", trns6, entries);
        data(&s);
        const litryn_result r = litryn_png_profile_read(s.bytes, s.size, &why);
        CHECK(entries == 2 ? r == LITRYN_OK
                           : r == LITRYN_ERROR_INVALID_ARGUMENT && why == LITRYN_PNG_MALFORMED);
    }
    /* Animation and cICP have their own reasons; an unknown critical chunk does not read. */
    static const char *const own[] = {"acTL", "cICP", "QQQQ", "IHDR"};
    static const litryn_png_refusal owned[] = {LITRYN_PNG_ANIMATION, LITRYN_PNG_HDR,
                                               LITRYN_PNG_MALFORMED, LITRYN_PNG_MALFORMED};
    for (size_t k = 0; k < 4; ++k)
    {
        s = start(3, 2);
        chunk(&s, own[k], text, sizeof(text));
        data(&s);
        CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
              why == owned[k]);
    }
    /* sRGB of any intent reads; twice, or after the data, malformed. */
    s = start(3, 2);
    chunk(&s, "sRGB", perceptual, 1);
    data(&s);
    CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_OK);
    s = start(3, 2);
    chunk(&s, "sRGB", intent, 1);
    chunk(&s, "sRGB", intent, 1);
    data(&s);
    CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_PNG_MALFORMED);
    /* IDAT after another chunk that follows IDAT does not read. */
    s = start(3, 2);
    static const unsigned char z[2] = {0x78, 0x01};
    chunk(&s, "IDAT", z, 2);
    chunk(&s, "tEXt", text, sizeof(text));
    chunk(&s, "IDAT", z, 2);
    chunk(&s, "IEND", NULL, 0);
    CHECK(litryn_png_profile_read(s.bytes, s.size, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          why == LITRYN_PNG_MALFORMED);
    puts("PASS PNG header reader and image profile");
    return colours() ? 0 : 1;
}
