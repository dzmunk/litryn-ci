#include "jpeg.h"
#include "jpeg_fixtures.h"
#include "resource_digest.h"
#include "test.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The JPEG profile (jpeg.h) against an independent decoder: each fixture's pixels are those
 * Pillow 12.3 (libjpeg-turbo, ISLOW, fancy upsampling) gives, by digest (tests/jpeg/README.md);
 * native and Wasm runs hold the same digests. Then malformed, refused and truncated bytes, the
 * memory bound, every allocation failure, and seeded random corruptions, none of which may read
 * out of bounds (sanitizer builds) or decode past a refusal. */

typedef struct expected
{
    const char *name;
    uint32_t width, height;
    unsigned components;
    litryn_jpeg_colour colour;
    bool progressive, adobe;
    const char *file, *pixels; /* SHA-256 of the bytes, and of the RGBA Pillow decodes. */
} expected;

static const expected fixtures[] = {
    {"grey.jpg", 33, 17, 1, LITRYN_JPEG_GREY, false, false,
     "0af30d98c2973f49878e2754cea9a5455f39dec717aeab82f087ae3a9360936e",
     "2cc33777d8ae32cdacf2666c4401708b60140274dab74b307045254f95340d49"},
    {"ycc444.jpg", 33, 17, 3, LITRYN_JPEG_YCBCR, false, false,
     "5d0124d77b9ce2a196957a4222f105736032a51264967274a45d3f95f1aa9fd0",
     "62036ce819a3eb08743058a704e1df8814b9f0c5f346d6df52e1973f52093784"},
    {"ycc422-progressive.jpg", 33, 17, 3, LITRYN_JPEG_YCBCR, true, false,
     "ed4bee0baa2161d171395b8118600bce167718e2201f4c7d2085aa9f5fc8a68f",
     "1b50d6488e1871dc5f0d8205f8ba871d5d79766d9ac144eaf4a54b6439ffc82c"},
    {"ycc420-restart.jpg", 33, 17, 3, LITRYN_JPEG_YCBCR, false, false,
     "da79c01872519610d904de256a795ab7a141fcf3d0eb671167cb9ad8e4984bc0",
     "155f976b447fa6cbd5e491d9b321de34d847ced381bc72e33282167663d3daaf"},
    {"ycc420-progressive-restart.jpg", 40, 23, 3, LITRYN_JPEG_YCBCR, true, false,
     "98d5f4932fcc6f1b65bcc5b3dcf8c033eb565e08622e8dcee0beb7e0dadd9e37",
     "7bd81401cd80e4f7def28aa093fbb691ae1359159e5a3e4460f239f49bc53b28"},
    {"rgb-adobe.jpg", 33, 17, 3, LITRYN_JPEG_RGB, false, false,
     "14354ee8eafaa6272c825d14b431b79c29aefcf9e652dbe7cdef2ad1e483e81f",
     "f379e798b84eb6e924c5f12d904a767ece269c0322a1edf626a7c5f5c9c4baf2"},
    {"cmyk-adobe-progressive.jpg", 33, 17, 4, LITRYN_JPEG_CMYK, true, true,
     "aafdbe77b87559fa5ffd556e118ead4fd70121420cad5d74756c69dacd682446",
     "f379e798b84eb6e924c5f12d904a767ece269c0322a1edf626a7c5f5c9c4baf2"},
    {"ycc411.jpg", 33, 17, 3, LITRYN_JPEG_YCBCR, false, false,
     "6375b3bc9e0d287b891bf2caa1f603781c71f3c6ef6570e58a640af9d8742078",
     "ac06216c0e0fddf32d14a2cb11e6899a7d78790db8acb7b2d5acec14f4693143"},
    {"ycc440.jpg", 33, 17, 3, LITRYN_JPEG_YCBCR, false, false,
     "ea482f7b3535f1d6739d266ba1948e8191b65de7d1daa87fbd8c8f9c22aaa53e",
     "4adb3edc8346c73048d6eb0d3b90aa1359efc00b6998610f851a7b6d5a210310"},
    {"ycc420-narrow.jpg", 2, 9, 3, LITRYN_JPEG_YCBCR, false, false,
     "005b09f3c2ab29b892fc9d1e75b8817990c013577c5195c3a0a5856d61953c3e",
     "6165c0ba8133b2bf024689be2bc5b910838df577d8aec4b23e9db94ef3c1a996"},
    {"one-pixel.jpg", 1, 1, 3, LITRYN_JPEG_YCBCR, false, false,
     "17f9ad3eb46b3a2a2b56f895193a5caace851e96454c77e9f48e2462f4b5904d",
     "29b52787bcda3cf182382dca9dab682abce54c82c17337fa3878616c7747b376"},
    {"ycck-adobe.jpg", 33, 17, 4, LITRYN_JPEG_YCCK, false, true,
     "b7e983e95baf46c3d85d5a4de58de4196a9992c63d365555e65e7bedc1f966e4",
     "4187112c398cdc13e2bc22b98d25e20f85f21d8a912c1419774d387af50d322e"},
};

static const jpeg_fixture *fixture(const char *name)
{
    for (size_t i = 0; i < sizeof(jpeg_fixtures) / sizeof(jpeg_fixtures[0]); ++i)
    {
        if (!strcmp(jpeg_fixtures[i].name, name))
        {
            return &jpeg_fixtures[i];
        }
    }
    CHECK(false); /* Every fixture named is embedded. */
    return NULL;
}

static bool hex_digest(const unsigned char *bytes, size_t count, const char *hex)
{
    unsigned char digest[32];
    CHECK(litryn_resource_digest(bytes, count, digest) == LITRYN_OK);
    char text[65];
    for (size_t i = 0; i < 32; ++i)
    {
        static const char digits[] = "0123456789abcdef";
        text[2 * i] = digits[digest[i] >> 4];
        text[2 * i + 1] = digits[digest[i] & 15];
    }
    text[64] = 0;
    return !strcmp(text, hex);
}

static void release(litryn_allocator a, unsigned char *rgba, const litryn_jpeg_header *h)
{
    litryn_deallocate(a, rgba, (size_t)h->width * h->height * 4, _Alignof(max_align_t));
}

/* Decodes bytes, expecting `why` (ADMITTED: success), and frees what it made. */
static litryn_jpeg_refusal outcome(const unsigned char *bytes, size_t count, size_t memory)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_jpeg_header h;
    unsigned char *rgba = NULL;
    size_t peak = 0;
    const litryn_result r = litryn_jpeg_decode(a, bytes, count, memory, &h, &rgba, &peak);
    CHECK(peak <= memory);
    if (r == LITRYN_OK)
    {
        CHECK(rgba && h.refusal == LITRYN_JPEG_ADMITTED);
        release(a, rgba, &h);
    }
    else
    {
        CHECK(!rgba && h.refusal != LITRYN_JPEG_ADMITTED);
        CHECK(r == (h.refusal == LITRYN_JPEG_LIMIT ? LITRYN_ERROR_LIMIT
                                                   : LITRYN_ERROR_INVALID_ARGUMENT));
    }
    CHECK(!state.live_count && !state.metadata_error);
    /* Checked only (no rgba), the same verdict on every byte, holding no more: what the full
     * decode refuses but for memory, the check refuses for the same reason. */
    litryn_jpeg_header checked;
    size_t check_peak = 0;
    const litryn_result c =
        litryn_jpeg_decode(a, bytes, count, memory, &checked, NULL, &check_peak);
    CHECK(!state.live_count && check_peak <= memory);
    if (h.refusal != LITRYN_JPEG_LIMIT)
    {
        CHECK(c == r && (r != LITRYN_OK || checked.refusal == LITRYN_JPEG_ADMITTED));
        CHECK(r == LITRYN_OK ? check_peak < peak : checked.refusal == h.refusal);
    }
    return r == LITRYN_OK ? LITRYN_JPEG_ADMITTED : h.refusal;
}

static void conformance(void)
{
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i)
    {
        const expected *e = &fixtures[i];
        const jpeg_fixture *f = fixture(e->name);
        CHECK(hex_digest(f->bytes, f->size, e->file));
        litryn_jpeg_header h;
        CHECK(litryn_jpeg_header_read(f->bytes, f->size, &h) == LITRYN_OK);
        CHECK(h.width == e->width && h.height == e->height && h.components == e->components &&
              h.colour == e->colour && h.progressive == e->progressive && h.adobe == e->adobe);
        test_allocator_state state = {0};
        const litryn_allocator a = test_allocator_make(&state);
        unsigned char *rgba = NULL;
        size_t peak = 0;
        CHECK(litryn_jpeg_decode(a, f->bytes, f->size, SIZE_MAX, &h, &rgba, &peak) == LITRYN_OK);
        if (!hex_digest(rgba, (size_t)h.width * h.height * 4, e->pixels))
        {
            fprintf(stderr, "jpeg %s: pixels differ from the reference decoder's\n", e->name);
        }
        CHECK(hex_digest(rgba, (size_t)h.width * h.height * 4, e->pixels));
        release(a, rgba, &h);
        /* The memory bound: exactly the peak decodes, one byte less refuses LIMIT. */
        CHECK(outcome(f->bytes, f->size, peak) == LITRYN_JPEG_ADMITTED);
        CHECK(outcome(f->bytes, f->size, peak - 1) == LITRYN_JPEG_LIMIT);
        /* Every allocation failure: OUT_OF_MEMORY, nothing left behind. */
        const size_t sites = state.attempts;
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            litryn_jpeg_header fh;
            unsigned char *out = NULL;
            CHECK(litryn_jpeg_decode(test_allocator_make(&failing), f->bytes, f->size, SIZE_MAX,
                                     &fh, &out, &peak) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!out && !failing.live_count && !failing.metadata_error);
        }
        CHECK(!state.live_count && !state.metadata_error);
    }
}

/* A fixture's bytes with `insert` placed after SOI (an extra segment), or the bytes from `at` on
 * replaced by `with`. */
typedef struct edited
{
    unsigned char bytes[16384];
    size_t size;
} edited;

static edited copy_of(const char *name)
{
    const jpeg_fixture *f = fixture(name);
    edited e = {.size = f->size};
    CHECK(f->size <= sizeof(e.bytes));
    memcpy(e.bytes, f->bytes, f->size);
    return e;
}

static edited with_segment(const char *name, const unsigned char *segment, size_t length)
{
    edited e = copy_of(name);
    CHECK(e.size + length <= sizeof(e.bytes));
    memmove(e.bytes + 2 + length, e.bytes + 2, e.size - 2);
    memcpy(e.bytes + 2, segment, length);
    e.size += length;
    return e;
}

static size_t find(const edited *e, const unsigned char *needle, size_t length)
{
    for (size_t i = 0; i + length <= e->size; ++i)
    {
        if (!memcmp(e->bytes + i, needle, length))
        {
            return i;
        }
    }
    CHECK(false); /* Every edit finds its bytes. */
    return 0;
}

static const char *pixels_of(const char *name)
{
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i)
    {
        if (!strcmp(fixtures[i].name, name))
        {
            return fixtures[i].pixels;
        }
    }
    CHECK(false);
    return NULL;
}

/* Bytes that decode to `pixels` (a fixture's digest) as an image `length` bytes long. */
static bool trailed(const unsigned char *bytes, size_t count, size_t length, const char *pixels)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_jpeg_header h;
    unsigned char *rgba = NULL;
    size_t peak = 0;
    CHECK(litryn_jpeg_decode(a, bytes, count, SIZE_MAX, &h, &rgba, &peak) == LITRYN_OK);
    const bool same =
        h.length == length && hex_digest(rgba, (size_t)h.width * h.height * 4, pixels);
    release(a, rgba, &h);
    CHECK(!state.live_count);
    return same;
}

/* An ICC profile built here, as an RGB display profile to XYZ (ICC.1 v2): colorants and one tone
 * curve tag the three TRC tags share, either sRGB's parametric curve or `points` samples of
 * `curve`; `extra` adds a tag of that signature (a lookup table). */
typedef struct profile_bytes
{
    unsigned char bytes[8192];
    size_t size;
} profile_bytes;

static void put32(unsigned char *at, uint32_t v)
{
    at[0] = (unsigned char)(v >> 24);
    at[1] = (unsigned char)(v >> 16);
    at[2] = (unsigned char)(v >> 8);
    at[3] = (unsigned char)v;
}

static uint32_t sig(const char *name)
{
    return (uint32_t)(unsigned char)name[0] << 24 | (uint32_t)(unsigned char)name[1] << 16 |
           (uint32_t)(unsigned char)name[2] << 8 | (unsigned char)name[3];
}

/* x^(1/5) for x in [0, 1], by Newton's method (no libm). */
static double fifth_root(double x)
{
    if (x <= 0)
    {
        return 0;
    }
    double r = 1;
    for (int i = 0; i < 60; ++i)
    {
        const double r4 = r * r * r * r;
        r -= (r4 * r - x) / (5 * r4);
    }
    return r;
}

/* The sRGB curve (IEC 61966-2-1), and a gamma 2.2 curve, at v in [0, 1]. */
static double srgb_light(double v)
{
    if (v <= 0.04045)
    {
        return v / 12.92;
    }
    const double x = (v + 0.055) / 1.055;
    return x * x * fifth_root(x * x); /* x^2.4 */
}

static double gamma22_light(double v)
{
    return v * v * fifth_root(v); /* v^2.2 */
}

static profile_bytes make_profile(const int32_t colorants[3][3], double (*curve)(double),
                                  unsigned points, const char *extra)
{
    profile_bytes p = {.size = 0};
    memset(p.bytes, 0, sizeof(p.bytes));
    const unsigned tags = 6 + (extra != NULL);
    size_t at = 132 + 12 * (size_t)tags;
    put32(p.bytes + 8, 0x02100000u); /* Version 2.1. */
    put32(p.bytes + 12, sig("mntr"));
    put32(p.bytes + 16, sig("RGB "));
    put32(p.bytes + 20, sig("XYZ "));
    put32(p.bytes + 36, sig("acsp"));
    put32(p.bytes + 128, tags);
    static const char *const names[3] = {"rXYZ", "gXYZ", "bXYZ"};
    for (size_t c = 0; c < 3; ++c)
    {
        put32(p.bytes + 132 + 12 * c, sig(names[c]));
        put32(p.bytes + 136 + 12 * c, (uint32_t)at);
        put32(p.bytes + 140 + 12 * c, 20);
        put32(p.bytes + at, sig("XYZ "));
        for (size_t axis = 0; axis < 3; ++axis)
        {
            put32(p.bytes + at + 8 + 4 * axis, (uint32_t)colorants[c][axis]);
        }
        at += 20;
    }
    const size_t trc = at;
    size_t trc_length;
    if (!curve)
    {
        static const int32_t srgb[5] = {157286, 62119, 3417, 5072, 2651};
        put32(p.bytes + at, sig("para"));
        p.bytes[at + 8] = 0;
        p.bytes[at + 9] = 3;
        for (size_t i = 0; i < 5; ++i)
        {
            put32(p.bytes + at + 12 + 4 * i, (uint32_t)srgb[i]);
        }
        trc_length = 32;
    }
    else
    {
        put32(p.bytes + at, sig("curv"));
        put32(p.bytes + at + 8, points);
        for (unsigned k = 0; k < points; ++k)
        {
            const double y = curve((double)k / (points - 1)) * 65535 + 0.5;
            const unsigned v = y >= 65535 ? 65535u : (unsigned)y;
            p.bytes[at + 12 + 2 * k] = (unsigned char)(v >> 8);
            p.bytes[at + 13 + 2 * k] = (unsigned char)v;
        }
        trc_length = 12 + 2 * (size_t)points;
    }
    at += (trc_length + 3) & ~(size_t)3;
    static const char *const curves[3] = {"rTRC", "gTRC", "bTRC"};
    for (size_t c = 0; c < 3; ++c)
    {
        put32(p.bytes + 168 + 12 * c, sig(curves[c]));
        put32(p.bytes + 172 + 12 * c, (uint32_t)trc);
        put32(p.bytes + 176 + 12 * c, (uint32_t)trc_length);
    }
    if (extra)
    {
        put32(p.bytes + 204, sig(extra));
        put32(p.bytes + 208, (uint32_t)at);
        put32(p.bytes + 212, 32);
        put32(p.bytes + at, sig("mft2"));
        at += 32;
    }
    p.size = at;
    put32(p.bytes, (uint32_t)at);
    CHECK(at <= sizeof(p.bytes));
    return p;
}

/* A fixture with a profile cut into `parts` slices, in APP2 segments in file order: the i-th
 * segment is part order[i] of `count` and holds slice order[i] (part 0 holds the first slice),
 * and order[i] LEFT_OUT writes no segment. */
#define LEFT_OUT 1000u

static edited with_profile(const char *name, const profile_bytes *p, unsigned parts,
                           const unsigned *order, unsigned count)
{
    edited e = copy_of(name);
    unsigned char segments[12288];
    size_t length = 0;
    const size_t slice = (p->size + parts - 1) / parts;
    for (unsigned i = 0; i < parts; ++i)
    {
        if (order[i] == LEFT_OUT)
        {
            continue;
        }
        const size_t from = (order[i] ? order[i] - 1 : 0) * slice;
        CHECK(from < p->size);
        const size_t bytes = from + slice <= p->size ? slice : p->size - from;
        const size_t segment = 2 + 14 + bytes;
        CHECK(length + 2 + segment <= sizeof(segments));
        segments[length] = 0xFF;
        segments[length + 1] = 0xE2;
        segments[length + 2] = (unsigned char)(segment >> 8);
        segments[length + 3] = (unsigned char)segment;
        memcpy(segments + length + 4, "ICC_PROFILE", 12);
        segments[length + 16] = (unsigned char)order[i];
        segments[length + 17] = (unsigned char)count;
        memcpy(segments + length + 18, p->bytes + from, bytes);
        length += 2 + segment;
    }
    CHECK(e.size + length <= sizeof(e.bytes));
    memmove(e.bytes + 2 + length, e.bytes + 2, e.size - 2);
    memcpy(e.bytes + 2, segments, length);
    e.size += length;
    return e;
}

/* An embedded ICC profile is judged for the samples (icc.h): sRGB by its colorimetry (colorants
 * within 0.001 of IEC 61966-2-1's adapted to D50, the sRGB curve as parameters or samples, no
 * lookup tables) is the samples' device space, any other usable profile is carried to PDF, and the
 * pixels are those without it either way. Incomplete, repeated and malformed parts refuse, as do a
 * profile for other colours than the samples', another class or version. */
static void profiles(void)
{
    static const int32_t srgb[3][3] = {
        {28578, 14581, 912}, {25235, 46981, 6362}, {9375, 3972, 46799}};
    static const int32_t p3[3][3] = {
        {33771, 15810, -72}, {19050, 45216, 2752}, {8601, 4510, 47076}};
    const char *pixels = pixels_of("ycc444.jpg");
    static const unsigned one[1] = {1};
    static const unsigned three[3] = {3, 1, 2};
    const profile_bytes para = make_profile(srgb, NULL, 0, NULL);
    const profile_bytes sampled = make_profile(srgb, srgb_light, 1024, NULL);
    const profile_bytes coarse = make_profile(srgb, srgb_light, 26, NULL);
    edited e = with_profile("ycc444.jpg", &para, 1, one, 1);
    litryn_jpeg_header h;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK && h.profile &&
          h.verdict == LITRYN_ICC_SRGB);
    CHECK(trailed(e.bytes, e.size, e.size, pixels));
    e = with_profile("ycc444.jpg", &sampled, 3, three, 3);
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK && h.profile &&
          h.verdict == LITRYN_ICC_SRGB);
    CHECK(trailed(e.bytes, e.size, e.size, pixels));
    /* The parts, in sequence order whatever their order in the file, are the profile's bytes. */
    litryn_icc_parts parts;
    CHECK(litryn_jpeg_profile_parts(e.bytes, e.size, &parts) == LITRYN_OK && parts.count == 3);
    size_t at = 0;
    for (unsigned k = 0; k < parts.count; ++k)
    {
        CHECK(at + parts.lengths[k] <= sampled.size &&
              !memcmp(parts.bytes[k], sampled.bytes + at, parts.lengths[k]));
        at += parts.lengths[k];
    }
    CHECK(at == sampled.size);
    e = with_profile("ycc444.jpg", &coarse, 1, one, 1);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_ADMITTED);
    CHECK(litryn_jpeg_header_read(fixture("ycc444.jpg")->bytes, fixture("ycc444.jpg")->size, &h) ==
              LITRYN_OK &&
          !h.profile);
    CHECK(litryn_jpeg_profile_parts(fixture("ycc444.jpg")->bytes, fixture("ycc444.jpg")->size,
                                    &parts) == LITRYN_ERROR_INVALID_ARGUMENT);
    /* Not sRGB, carried as they are: Display P3's colorants, a gamma 2.2 curve, a lookup table,
     * too few samples. The pixels are the same. */
    const profile_bytes others[] = {
        make_profile(p3, NULL, 0, NULL), make_profile(srgb, gamma22_light, 1024, NULL),
        make_profile(srgb, NULL, 0, "A2B0"), make_profile(srgb, srgb_light, 4, NULL)};
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
    {
        e = with_profile("ycc444.jpg", &others[i], 1, one, 1);
        CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK && h.profile &&
              h.verdict == LITRYN_ICC_PROFILE);
        CHECK(trailed(e.bytes, e.size, e.size, pixels));
    }

    /* A version other than 2 or 4, a device link or abstract class, a Luv connection space. */
    static const struct
    {
        size_t at;
        uint32_t value;
    } unusable[] = {
        {8, 0},           {8, 0x05000000u}, {8, 0x03000000u}, {12, 0x6C696E6Bu}, {12, 0x61627374u},
        {20, 0x4C757620u}};

    for (size_t i = 0; i < sizeof(unusable) / sizeof(unusable[0]); ++i)
    {
        profile_bytes p = others[0];
        put32(p.bytes + unusable[i].at, unusable[i].value);
        e = with_profile("ycc444.jpg", &p, 1, one, 1);
        CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_ERROR_INVALID_ARGUMENT &&
              h.refusal == LITRYN_JPEG_PROFILE);
        CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    }
    /* Version 4 and an output profile are carried. */
    profile_bytes v4 = others[0];
    put32(v4.bytes + 8, 0x04300000u);
    put32(v4.bytes + 12, sig("prtr"));
    e = with_profile("ycc444.jpg", &v4, 1, one, 1);
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK &&
          h.verdict == LITRYN_ICC_PROFILE);
    /* A grey profile on grey samples is carried; on colour samples it refuses. */
    profile_bytes grey = others[0];
    put32(grey.bytes + 16, sig("GRAY"));
    e = with_profile("grey.jpg", &grey, 1, one, 1);
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK &&
          h.verdict == LITRYN_ICC_PROFILE && h.components == 1);
    e = with_profile("ycc444.jpg", &grey, 1, one, 1);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    /* Parts: one missing, one repeated, a zero sequence number, a count past the parts. */
    static const unsigned missing[3] = {1, LEFT_OUT, 3};
    static const unsigned repeated[3] = {1, 1, 3};
    static const unsigned zero[3] = {0, 2, 3};
    const unsigned *bad[3] = {missing, repeated, zero};
    for (size_t i = 0; i < 3; ++i)
    {
        e = with_profile("ycc444.jpg", &sampled, 3, bad[i], 3);
        CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    }
    e = with_profile("ycc444.jpg", &sampled, 3, three, 4);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    /* A profile whose size passes its bytes, and an sRGB profile on grey samples. */
    profile_bytes cut = para;
    put32(cut.bytes, (uint32_t)cut.size + 4);
    e = with_profile("ycc444.jpg", &cut, 1, one, 1);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    e = with_profile("grey.jpg", &para, 1, one, 1);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
    /* A profile part between a progressive JPEG's scans: not before the first, so refused. */
    e = copy_of("ycc422-progressive.jpg");
    size_t second_scan = find(&e, (const unsigned char *)"\xFF\xDA", 2) + 2;
    while (second_scan + 1 < e.size &&
           !(e.bytes[second_scan] == 0xFF &&
             (e.bytes[second_scan + 1] == 0xDA || e.bytes[second_scan + 1] == 0xC4)))
    {
        ++second_scan;
    }
    const edited part = with_profile("ycc422-progressive.jpg", &para, 1, one, 1);
    const size_t segment = part.size - e.size;
    CHECK(second_scan + 1 < e.size && e.size + segment <= sizeof(e.bytes));
    memmove(e.bytes + second_scan + segment, e.bytes + second_scan, e.size - second_scan);
    memcpy(e.bytes + second_scan, part.bytes + 2, segment);
    e.size += segment;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK && !h.profile);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_PROFILE);
}

static void refusals(void)
{
    /* Truncation anywhere, in a segment, the entropy data or a missing EOI, is the data ending
     * early, by the header too where it ends before the first scan; a byte after EOI is not. */
    edited e = copy_of("ycc420-progressive-restart.jpg");
    for (size_t cut = 3; cut < e.size; ++cut)
    {
        CHECK(outcome(e.bytes, cut, SIZE_MAX) == LITRYN_JPEG_TRUNCATED);
    }
    const size_t first_scan = find(&e, (const unsigned char *)"\xFF\xDA", 2);
    for (size_t cut = 3; cut < first_scan; ++cut)
    {
        litryn_jpeg_header h;
        CHECK(litryn_jpeg_header_read(e.bytes, cut, &h) == LITRYN_ERROR_INVALID_ARGUMENT &&
              h.refusal == LITRYN_JPEG_TRUNCATED);
    }
    /* Bytes after EOI are the file's: the image decodes as without them and is the bytes
     * through EOI (one more byte, then a whole second picture, as a phone writes one). */
    const jpeg_fixture *whole = fixture("ycc420-progressive-restart.jpg");
    e.bytes[e.size++] = 0;
    CHECK(trailed(e.bytes, e.size, whole->size, pixels_of(whole->name)));
    memcpy(e.bytes + whole->size, fixture("grey.jpg")->bytes, fixture("grey.jpg")->size);
    e.size = whole->size + fixture("grey.jpg")->size;
    CHECK(trailed(e.bytes, e.size, whole->size, pixels_of(whole->name)));
    /* A restart out of sequence. */
    e = copy_of("ycc420-restart.jpg");
    const size_t restart = find(&e, (const unsigned char *)"\xFF\xD0", 2);
    e.bytes[restart + 1] = 0xD1;
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_MALFORMED);
    /* Arithmetic coding and 12 bits: the coding refuses, by the header too. */
    e = copy_of("ycc444.jpg");
    const size_t sof = find(&e, (const unsigned char *)"\xFF\xC0", 2);
    e.bytes[sof + 1] = 0xC9;
    litryn_jpeg_header h;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_ERROR_INVALID_ARGUMENT &&
          h.refusal == LITRYN_JPEG_CODING);
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_CODING);
    e = copy_of("ycc444.jpg");
    e.bytes[sof + 4] = 12;
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_CODING);
    /* A height given by DNL. */
    e = copy_of("ycc444.jpg");
    e.bytes[sof + 5] = e.bytes[sof + 6] = 0;
    CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_CODING);
    /* Four components with no Adobe marker: readers disagree on their inversion. */
    e = copy_of("cmyk-adobe-progressive.jpg");
    const size_t app14 = find(&e, (const unsigned char *)"\xFF\xEE", 2);
    const size_t app14_length = 2 + ((size_t)e.bytes[app14 + 2] << 8 | e.bytes[app14 + 3]);
    memmove(e.bytes + app14, e.bytes + app14 + app14_length, e.size - app14 - app14_length);
    e.size -= app14_length;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_ERROR_INVALID_ARGUMENT &&
          h.refusal == LITRYN_JPEG_CODING);
    profiles();
    /* EXIF orientation read in both byte orders, applied by output: the pixels are as stored. */
    for (unsigned order = 0; order < 2; ++order)
    {
        for (unsigned value = 1; value <= 8; value += 5)
        {
            unsigned char exif[] = {
                0xFF, 0xE1, 0x00, 0x22, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
                0,    1,    0x01, 0x12, 0,   3,   0,   0,   0, 1, 0,   0,   0, 0,  0, 0, 0, 0};
            exif[29] = (unsigned char)value;
            if (order)
            {
                /* Little-endian: II, 42, offset 8, one entry, tag, SHORT, count 1, value. */
                static const unsigned char ii[] = {'I', 'I',  42,   0, 8, 0, 0, 0, 1,
                                                   0,   0x12, 0x01, 3, 0, 1, 0, 0, 0};
                memcpy(exif + 10, ii, sizeof(ii));
                exif[28] = (unsigned char)value;
                exif[29] = 0;
            }
            e = with_segment("ycc444.jpg", exif, sizeof(exif));
            CHECK(outcome(e.bytes, e.size, SIZE_MAX) == LITRYN_JPEG_ADMITTED);
            CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK &&
                  h.orientation == value);
            CHECK(trailed(e.bytes, e.size, e.size, pixels_of("ycc444.jpg")));
        }
    }
    /* JFIF density: 300 per inch read; zero in a unit malformed. */
    e = copy_of("ycc444.jpg");
    const size_t jfif = find(&e, (const unsigned char *)"JFIF", 4);
    e.bytes[jfif + 7] = 1;
    e.bytes[jfif + 8] = 1;
    e.bytes[jfif + 9] = 44;
    e.bytes[jfif + 10] = 0;
    e.bytes[jfif + 11] = 72;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_OK && h.density_unit == 1 &&
          h.density[0] == 300 && h.density[1] == 72);
    e.bytes[jfif + 11] = 0;
    CHECK(litryn_jpeg_header_read(e.bytes, e.size, &h) == LITRYN_ERROR_INVALID_ARGUMENT &&
          h.refusal == LITRYN_JPEG_MALFORMED);
    /* No signature, a PNG, nothing. */
    static const unsigned char png[] = {137, 80, 78, 71, 13, 10, 26, 10};
    CHECK(!litryn_jpeg_signature(png, sizeof(png)) && !litryn_jpeg_signature(png, 0));
    CHECK(outcome(png, sizeof(png), SIZE_MAX) == LITRYN_JPEG_MALFORMED);
}

/* Seeded random corruptions of every fixture: flipped bits, random bytes, 0xFF inserted as a
 * marker prefix, truncation. Each decodes or refuses; none reads outside its bytes. */
static void corruptions(void)
{
    uint64_t state = UINT64_C(88172645463325252);
    size_t decoded = 0;
    size_t refused = 0;
    for (size_t i = 0; i < sizeof(jpeg_fixtures) / sizeof(jpeg_fixtures[0]); ++i)
    {
        const jpeg_fixture *f = &jpeg_fixtures[i];
        for (unsigned round = 0; round < 600; ++round)
        {
            edited e = copy_of(f->name);
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            const unsigned kind = (unsigned)(state % 4);
            size_t size = e.size;
            if (kind == 0)
            {
                size = (size_t)(state >> 8) % e.size;
            }
            else
            {
                for (unsigned k = 0; k < 1 + (unsigned)((state >> 4) % 8); ++k)
                {
                    state ^= state << 13;
                    state ^= state >> 7;
                    state ^= state << 17;
                    const size_t at = (size_t)(state >> 16) % e.size;
                    e.bytes[at] = (unsigned char)(kind == 1   ? state >> 8
                                                  : kind == 2 ? e.bytes[at] ^ (1u << (state % 8))
                                                              : 0xFF);
                }
            }
            /* A heap copy of exactly `size` bytes, so a read past them is the sanitizer's. */
            test_allocator_state memory = {0};
            const litryn_allocator a = test_allocator_make(&memory);
            unsigned char *bytes = NULL;
            CHECK(litryn_allocate(a, size ? size : 1, 1, (void **)&bytes) == LITRYN_OK);
            memcpy(bytes, e.bytes, size);
            const litryn_jpeg_refusal why = outcome(bytes, size, (size_t)64 << 20);
            decoded += why == LITRYN_JPEG_ADMITTED;
            refused += why != LITRYN_JPEG_ADMITTED;
            litryn_deallocate(a, bytes, size ? size : 1, 1);
        }
    }
    CHECK(decoded && refused);
    /* The profile reader: an sRGB profile in three parts (parametric and sampled), its segments'
     * bytes corrupted as above but only there, then the whole decoded. */
    static const int32_t srgb[3][3] = {
        {28579, 14582, 913}, {25236, 46982, 6364}, {9377, 3973, 46804}};
    static const unsigned three[3] = {2, 3, 1};
    const profile_bytes profiles[2] = {make_profile(srgb, NULL, 0, NULL),
                                       make_profile(srgb, srgb_light, 256, NULL)};
    decoded = refused = 0;
    for (size_t i = 0; i < 2; ++i)
    {
        const edited clean = with_profile("ycc444.jpg", &profiles[i], 3, three, 3);
        const size_t span = clean.size - fixture("ycc444.jpg")->size;
        for (unsigned round = 0; round < 1500; ++round)
        {
            edited e = clean;
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            const unsigned kind = (unsigned)(state % 3);
            for (unsigned k = 0; k < 1 + (unsigned)((state >> 4) % 4); ++k)
            {
                state ^= state << 13;
                state ^= state >> 7;
                state ^= state << 17;
                const size_t at = 2 + (size_t)(state >> 16) % span;
                e.bytes[at] = (unsigned char)(kind == 0   ? state >> 8
                                              : kind == 1 ? e.bytes[at] ^ (1u << (state % 8))
                                                          : 0xFF);
            }
            test_allocator_state memory = {0};
            const litryn_allocator a = test_allocator_make(&memory);
            unsigned char *bytes = NULL;
            CHECK(litryn_allocate(a, e.size, 1, (void **)&bytes) == LITRYN_OK);
            memcpy(bytes, e.bytes, e.size);
            const litryn_jpeg_refusal why = outcome(bytes, e.size, (size_t)64 << 20);
            decoded += why == LITRYN_JPEG_ADMITTED;
            refused += why != LITRYN_JPEG_ADMITTED;
            litryn_deallocate(a, bytes, e.size, 1);
        }
    }
    CHECK(decoded && refused);
}

int main(void)
{
    conformance();
    refusals();
    corruptions();
    puts("PASS jpeg: baseline, progressive, restarts, grey, YCbCr 4:4:4 to 4:1:1, RGB, CMYK and "
         "YCCK as the reference decoder gives them; sRGB profiles and bytes after EOI admitted; "
         "truncation, coding, other profiles, orientation, "
         "density, memory bound, allocation failure and random corruption refused or decoded "
         "in bounds");
    return 0;
}
