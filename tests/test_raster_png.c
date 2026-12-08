#include "jpeg_fixtures.h"
#include "png_header.h"
#include "png_seeds.h"
#include "raster_image.h"
#include "resource_digest.h"
#include "test.h"
#include "tiff_fixtures.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Independently authored PNG fixture writer: stored DEFLATE blocks, literal
 * checksum recurrences and filter bytes. It never calls the production provider
 * or a PNG/zlib encoder. This is a tiny test witness, not a general codec. */
typedef struct specimen
{
    unsigned char bytes[4096];
    size_t size;
} specimen;

static void put32(unsigned char *p, uint32_t n)
{
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static uint32_t crc(const unsigned char *p, size_t n)
{
    uint32_t value = UINT32_MAX;
    for (size_t i = 0; i < n; ++i)
    {
        value ^= p[i];
        for (size_t bit = 0; bit < 8; ++bit)
        {
            value = (value >> 1) ^ ((value & 1) != 0 ? UINT32_C(0xedb88320) : 0);
        }
    }
    return ~value;
}

static void chunk(specimen *s, const char *type, const unsigned char *data, size_t count)
{
    put32(s->bytes + s->size, (uint32_t)count);
    memcpy(s->bytes + s->size + 4, type, 4);
    if (count != 0)
    {
        memcpy(s->bytes + s->size + 8, data, count);
    }
    put32(s->bytes + s->size + 8 + count, crc(s->bytes + s->size + 4, count + 4));
    s->size += count + 12;
}

static specimen make_png(uint32_t width, uint32_t height, unsigned char color,
                         const unsigned char *raw, size_t length, bool split, bool srgb)
{
    specimen s = {.bytes = {137, 80, 78, 71, 13, 10, 26, 10}, .size = 8};
    unsigned char ihdr[13] = {0};
    put32(ihdr, width);
    put32(ihdr + 4, height);
    ihdr[8] = 8;
    ihdr[9] = color;
    chunk(&s, "IHDR", ihdr, sizeof(ihdr));
    if (srgb)
    {
        const unsigned char intent = 0;
        chunk(&s, "sRGB", &intent, 1);
    }
    unsigned char z[2048] = {0x78, 0x01, 0x01};
    z[3] = (unsigned char)length;
    z[4] = (unsigned char)(length >> 8);
    const uint16_t inverse = (uint16_t)~(uint16_t)length;
    z[5] = (unsigned char)inverse;
    z[6] = (unsigned char)(inverse >> 8);
    memcpy(z + 7, raw, length);
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < length; ++i)
    {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    put32(z + 7 + length, (b << 16) | a);
    if (split)
    {
        chunk(&s, "IDAT", z, 3);
        chunk(&s, "IDAT", z + 3, length + 8);
    }
    else
    {
        chunk(&s, "IDAT", z, length + 11);
    }
    chunk(&s, "IEND", NULL, 0);
    return s;
}

static litryn_raster_limits limits(void)
{
    return (litryn_raster_limits){
        .encoded_bytes = 512, .pixels = 64, .memory_bytes = 1024 * 1024, .dimension = 8};
}

/* An image's pixels, decoded on demand; held until its owner's last destroy or a release. */
static const unsigned char *pixels(litryn_raster_image *image)
{
    const unsigned char *rgba = NULL;
    CHECK(litryn_raster_image_pixels(image, &rgba) == LITRYN_OK && rgba);
    return rgba;
}

static bool reject(specimen s, litryn_raster_limits cap, litryn_result expected, bool preallocated)
{
    test_allocator_state state = {0};
    litryn_raster_image *sentinel = (litryn_raster_image *)&state;
    litryn_raster_image *out = sentinel;
    CHECK(litryn_raster_image_create(test_allocator_make(&state), s.bytes, s.size, cap, NULL, &out,
                                     NULL) == expected);
    CHECK(out == sentinel && state.live_count == 0 && !state.metadata_error);
    CHECK(preallocated ? state.attempts == 0 : state.attempts > 0);
    return true;
}

static bool pixels_and_allocators(void)
{
    const unsigned char rgba[] = {0, 255, 0,  0,  255, 0,  128, 255, 0,
                                  0, 12,  34, 56, 78,  90, 87,  65,  43};
    const unsigned char expected[] = {255, 0,  0,  255, 0,  128, 255, 0,
                                      12,  34, 56, 78,  90, 87,  65,  43};
    const specimen s = make_png(2, 2, 6, rgba, sizeof(rgba), true, true);
    const specimen original = s;
    test_allocator_state state = {0};
    litryn_raster_image *out = NULL;
    CHECK(litryn_raster_image_create(test_allocator_make(&state), s.bytes, s.size, limits(), NULL,
                                     &out, NULL) == LITRYN_OK);
    const litryn_raster_view view = litryn_raster_image_view(out);
    CHECK(view.width == 2 && view.height == 2 && view.bytes == sizeof(expected) && !view.rgba);
    CHECK(view.peak_bytes > view.retained_bytes && view.peak_bytes <= limits().memory_bytes);
    CHECK(state.live_count == 3); /* The owner, its bytes and its outline: no pixels. */
    const size_t attempts = state.attempts;
    CHECK(memcmp(pixels(out), expected, sizeof(expected)) == 0);
    litryn_raster_image_pixels_release(out, false);
    const size_t peak = view.peak_bytes;
    litryn_raster_image_destroy(out);
    CHECK(state.live_count == 0 && !state.metadata_error);
    CHECK(s.size == original.size && memcmp(s.bytes, original.bytes, s.size) == 0);
    CHECK(attempts > 5);
    for (size_t fail = 1; fail <= attempts; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        out = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&failing), s.bytes, s.size, limits(),
                                         NULL, &out, NULL) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(out == NULL && failing.live_count == 0 && !failing.metadata_error);
    }
    litryn_raster_limits cap = limits();
    cap.memory_bytes = peak - 1;
    CHECK(reject(s, cap, LITRYN_ERROR_LIMIT, false));
    cap.memory_bytes = peak;
    CHECK(litryn_raster_image_create(test_allocator_make(&state), s.bytes, s.size, cap, NULL, &out,
                                     NULL) == LITRYN_OK);
    litryn_raster_image_destroy(out);
    CHECK(state.live_count == 0 && !state.metadata_error);
    printf("PASS exact RGBA, split stream, sRGB and %zu allocation failures\n", attempts);
    return true;
}

static bool filters(void)
{
    /* The same two RGB pixels on two rows, encoded independently for each PNG
     * filter. Literal expected pixels also prove no alpha/gamma premultiplication. */
    const unsigned char rows[5][14] = {{0, 10, 20, 30, 50, 60, 70, 0, 20, 30, 40, 60, 70, 80},
                                       {1, 10, 20, 30, 40, 40, 40, 1, 20, 30, 40, 40, 40, 40},
                                       {2, 10, 20, 30, 50, 60, 70, 2, 10, 10, 10, 10, 10, 10},
                                       {3, 10, 20, 30, 45, 50, 55, 3, 15, 20, 25, 25, 25, 25},
                                       {4, 10, 20, 30, 40, 40, 40, 4, 10, 10, 10, 10, 10, 10}};
    const unsigned char expected[] = {10, 20, 30, 255, 50, 60, 70, 255,
                                      20, 30, 40, 255, 60, 70, 80, 255};
    for (size_t i = 0; i < 5; ++i)
    {
        const specimen s = make_png(2, 2, 2, rows[i], sizeof(rows[i]), false, false);
        test_allocator_state state = {0};
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&state), s.bytes, s.size, limits(),
                                         NULL, &image, NULL) == LITRYN_OK);
        CHECK(memcmp(pixels(image), expected, sizeof(expected)) == 0);
        litryn_raster_image_destroy(image);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    puts("PASS five independently specified PNG filters and RGB alpha expansion");
    return true;
}

/* `good` with a pHYs chunk after its IHDR, or after its first IDAT when `late`. */
static specimen with_physical(specimen good, unsigned char unit, size_t length, bool twice,
                              bool late)
{
    specimen s = {.size = 0};
    const size_t split = late ? 33 + 12 +
                                    ((size_t)good.bytes[33] << 24 | (size_t)good.bytes[34] << 16 |
                                     (size_t)good.bytes[35] << 8 | good.bytes[36])
                              : 33;
    memcpy(s.bytes, good.bytes, split);
    s.size = split;
    unsigned char physical[10] = {0, 0, 11, 196, 0, 0, 11, 196, unit, 0}; /* 3012 per unit */
    for (unsigned k = 0; k < (twice ? 2u : 1u); ++k)
    {
        chunk(&s, "pHYs", physical, length);
    }
    memcpy(s.bytes + s.size, good.bytes + split, good.size - split);
    s.size += good.size - split;
    return s;
}

/* A stored resolution changes no pixel: the same decode with or without it; it may appear once,
 * before the data, with a unit of 0 or 1. */
static bool physical_resolution(void)
{
    const unsigned char rgba[] = {0, 255, 0,  0,  255, 0,  128, 255, 0,
                                  0, 12,  34, 56, 78,  90, 87,  65,  43};
    const specimen plain = make_png(2, 2, 6, rgba, sizeof(rgba), false, false);
    for (unsigned char unit = 0; unit < 2; ++unit)
    {
        const specimen s = with_physical(plain, unit, 9, false, false);
        test_allocator_state state = {0};
        litryn_raster_image *out = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&state), s.bytes, s.size, limits(),
                                         NULL, &out, NULL) == LITRYN_OK);
        litryn_raster_image *reference = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), plain.bytes, plain.size,
                                         limits(), NULL, &reference, NULL) == LITRYN_OK);
        const litryn_raster_view a = litryn_raster_image_view(out);
        const litryn_raster_view b = litryn_raster_image_view(reference);
        CHECK(a.width == 2 && a.height == 2 && a.bytes == b.bytes &&
              !memcmp(pixels(out), pixels(reference), a.bytes) && a.encoded_bytes == s.size);
        litryn_raster_image_destroy(reference);
        litryn_raster_image_destroy(out);
        CHECK(state.live_count == 0 && !state.metadata_error);
    }
    CHECK(reject(with_physical(plain, 2, 9, false, false), limits(), LITRYN_ERROR_INVALID_ARGUMENT,
                 true));
    CHECK(reject(with_physical(plain, 1, 8, false, false), limits(), LITRYN_ERROR_INVALID_ARGUMENT,
                 true));
    CHECK(reject(with_physical(plain, 1, 9, true, false), limits(), LITRYN_ERROR_INVALID_ARGUMENT,
                 true));
    CHECK(reject(with_physical(plain, 1, 9, false, true), limits(), LITRYN_ERROR_INVALID_ARGUMENT,
                 true));
    /* In metres, a resolution is never zero; as an aspect it may be anything. */
    specimen zero = with_physical(plain, 1, 9, false, false);
    memset(zero.bytes + 33 + 8, 0, 4);
    put32(zero.bytes + 33 + 17, crc(zero.bytes + 33 + 4, 13));
    CHECK(reject(zero, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    puts("PASS a pHYs resolution is admitted once before the data and changes no pixel");
    return true;
}

static bool invalid_and_limits(void)
{
    const unsigned char raw[] = {0, 1, 2, 3, 4};
    const specimen good = make_png(1, 1, 6, raw, sizeof(raw), false, false);
    for (size_t size = 0; size < good.size; ++size)
    {
        specimen s = good;
        s.size = size;
        CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    }
    for (size_t at = 0; at < good.size; ++at)
    {
        specimen s = good;
        s.bytes[at] ^= 0x80;
        CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    }
    specimen s = good;
    s.bytes[s.size++] = 0;
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    s = good;
    s.size -= 12;
    /* An EXIF orientation after the data is read: a quarter turn (6), applied by output. */
    static const unsigned char turned[26] = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0,
                                             3,   0,   0, 0,  1, 0, 6, 0, 0, 0, 0,    0,    0};
    chunk(&s, "eXIf", turned, sizeof(turned));
    chunk(&s, "IEND", NULL, 0);
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), s.bytes, s.size, limits(), NULL,
                                     &image, NULL) == LITRYN_OK &&
          litryn_raster_image_view(image).image_colour.orientation == 6);
    litryn_raster_image_destroy(image);
    /* Recompute only the independently authored chunk CRC to reach actual
     * unsupported-header and decompression checks, rather than a CRC refusal. */
    const size_t header_offsets[] = {24, 25, 26, 27, 28};
    const unsigned char invalid[] = {3, 5, 1, 1, 2}; /* No such depth, type, method or interlace. */
    for (size_t i = 0; i < sizeof(invalid); ++i)
    {
        s = good;
        s.bytes[header_offsets[i]] = invalid[i];
        put32(s.bytes + 29, crc(s.bytes + 12, 17));
        CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    }
    s = good;
    s.bytes[46] ^= 1; /* Stored-block inverse length, not a PNG checksum. */
    put32(s.bytes + 57, crc(s.bytes + 37, 20));
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    s = good;
    s.bytes[56] ^= 1; /* Adler checksum, with a valid outer CRC. */
    put32(s.bytes + 57, crc(s.bytes + 37, 20));
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    const unsigned char bad_filter[] = {5, 1, 2, 3, 4};
    s = make_png(1, 1, 6, bad_filter, sizeof(bad_filter), false, false);
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    s = make_png(1, 1, 6, raw, sizeof(raw) - 1, false, false);
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    /* Complete valid compressed stream followed by one extra byte in IDAT. */
    s = good;
    unsigned char extended[17] = {0};
    memcpy(extended, good.bytes + 41, 16);
    s.size = 33;
    chunk(&s, "IDAT", extended, sizeof(extended));
    chunk(&s, "IEND", NULL, 0);
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    const unsigned char excess[] = {0, 1, 2, 3, 4, 5};
    s = make_png(1, 1, 6, excess, sizeof(excess), false, false);
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, false));
    litryn_raster_limits cap = limits();
    cap.encoded_bytes = good.size - 1;
    CHECK(reject(good, cap, LITRYN_ERROR_LIMIT, true));
    cap = limits();
    cap.memory_bytes = 1;
    CHECK(reject(good, cap, LITRYN_ERROR_LIMIT, true));
    s = make_png(9, 1, 6, raw, sizeof(raw), false, false);
    CHECK(reject(s, limits(), LITRYN_ERROR_LIMIT, true));
    s = make_png(8, 8, 6, raw, sizeof(raw), false, false);
    cap = limits();
    cap.pixels = 63;
    CHECK(reject(s, cap, LITRYN_ERROR_LIMIT, true));
    s = make_png(UINT32_MAX, UINT32_MAX, 6, raw, sizeof(raw), false, false);
    CHECK(reject(s, limits(), LITRYN_ERROR_INVALID_ARGUMENT, true));
    s = make_png(UINT32_C(0x7fffffff), UINT32_C(0x7fffffff), 6, raw, sizeof(raw), false, false);
    cap = limits();
    cap.dimension = UINT32_MAX;
    cap.pixels = SIZE_MAX;
    CHECK(reject(s, cap, LITRYN_ERROR_LIMIT, true));
    puts("PASS exact framing/CRC, unsupported profiles, corrupt/excess stream and limits");
    return true;
}

static bool digest_equal(const unsigned char bytes[32], const char *hex)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i)
    {
        CHECK(digits[bytes[i] >> 4] == hex[i * 2]);
        CHECK(digits[bytes[i] & 15] == hex[i * 2 + 1]);
    }
    return true;
}

static bool digest_vectors(void)
{
    /* The PNG writers' CRC (png_header.h): the check value, then lengths 0 to 600 of varied
     * bytes against the bitwise witness above, whole and continued at every split. */
    CHECK(litryn_png_crc(0, (const unsigned char *)"123456789", 9) == UINT32_C(0xcbf43926));
    unsigned char varied[600];
    for (size_t i = 0; i < sizeof(varied); ++i)
    {
        varied[i] = (unsigned char)(i * 131u + (i >> 3) * 7u);
    }
    for (size_t n = 0; n <= sizeof(varied); n += n < 40 ? 1 : 37)
    {
        const uint32_t expected = crc(varied, n);
        CHECK(litryn_png_crc(0, varied, n) == expected);
        for (size_t split = 0; split <= n; split += 1 + split / 4)
        {
            CHECK(litryn_png_crc(litryn_png_crc(0, varied, split), varied + split, n - split) ==
                  expected);
        }
    }
    unsigned char digest[32];
    CHECK(litryn_resource_digest(NULL, 0, digest) == LITRYN_OK);
    CHECK(digest_equal(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK(litryn_resource_digest((const unsigned char *)"abc", 3, digest) == LITRYN_OK);
    CHECK(digest_equal(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    const char *long_message = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(litryn_resource_digest((const unsigned char *)long_message, 56, digest) == LITRYN_OK);
    CHECK(digest_equal(digest, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    /* Literal independent hashlib/OpenSSL outputs for bytes 0..n-1 exercise
     * both padding branches, unaligned input and complete block boundaries. */
    const size_t lengths[] = {55, 56, 63, 64, 65, 127, 128};
    const char *expected[] = {
        "463eb28e72f82e0a96c0a4cc53690c571281131f672aa229e0d45ae59b598b59",
        "da2ae4d6b36748f2a318f23e7ab1dfdf45acdc9d049bd80e59de82a60895f562",
        "29af2686fd53374a36b0846694cc342177e428d1647515f078784d69cdb9e488",
        "fdeab9acf3710362bd2658cdc9a29e8f9c757fcf9811603a8c447cd1d9151108",
        "4bfd2c8b6f1eec7a2afeb48b934ee4b2694182027e6d0fc075074f2fabb31781",
        "92ca0fa6651ee2f97b884b7246a562fa71250fedefe5ebf270d31c546bfea976",
        "471fb943aa23c511f6f72f8d1652d9c880cfa392ad80503120547703e56a2be5",
    };
    unsigned char input[129];
    for (size_t i = 0; i < sizeof(input); ++i)
    {
        input[i] = (unsigned char)(i - (i != 0 ? 1 : 0));
    }
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i)
    {
        CHECK(litryn_resource_digest(input + 1, lengths[i], digest) == LITRYN_OK);
        CHECK(digest_equal(digest, expected[i]));
    }
    /* Million-a published SHA-256 vector, using a real bounded allocation. */
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    void *memory = NULL;
    CHECK(litryn_allocate(a, 1000000, 1, &memory) == LITRYN_OK);
    memset(memory, 'a', 1000000);
    CHECK(litryn_resource_digest(memory, 1000000, digest) == LITRYN_OK);
    CHECK(digest_equal(digest, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    litryn_deallocate(a, memory, 1000000, 1);
    CHECK(state.live_count == 0 && !state.metadata_error);
    memset(digest, 0x79, sizeof(digest));
    const unsigned char sentinel[32] = {0x79};
    CHECK(litryn_resource_digest(NULL, 1, digest) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_resource_digest(input, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
#if SIZE_MAX > (UINT64_MAX / 8)
    CHECK(litryn_resource_digest(input, (size_t)(UINT64_MAX / 8) + 1, digest) ==
          LITRYN_ERROR_LIMIT);
#endif
    for (size_t i = 0; i < sizeof(digest); ++i)
    {
        CHECK(digest[i] == sentinel[0]);
    }
    CHECK(litryn_resource_digest(input + 1, 128, input) == LITRYN_OK);
    CHECK(digest_equal(input, expected[6]));
    puts("PASS independently specified SHA-256 vectors, padding, overlap and boundaries");
    return true;
}

static bool immutable_resource(void)
{
    const unsigned char raw[] = {0, 1, 2, 3, 4};
    specimen s = make_png(1, 1, 6, raw, sizeof(raw), false, false);
    const specimen original = s;
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(a, s.bytes, s.size, limits(), NULL, &image, NULL) ==
          LITRYN_OK);
    const litryn_raster_view view = litryn_raster_image_view(image);
    CHECK(digest_equal(view.digest,
                       "ade26d473c75b874b4db5ffbf620097659fce1ceae14797efe22dc2e3729e829"));
    CHECK(view.encoded_bytes == s.size && view.encoded != s.bytes);
    CHECK(memcmp(view.encoded, s.bytes, s.size) == 0);
    size_t live_bytes = 0;
    for (size_t i = 0; i < state.live_count; ++i)
    {
        live_bytes += state.live[i].size;
    }
    CHECK(view.retained_bytes == live_bytes);
    const size_t attempts = state.attempts;
    memset(s.bytes, 0x79, sizeof(s.bytes));
    CHECK(litryn_raster_image_retain(image) == LITRYN_OK);
    CHECK(state.attempts == attempts);
    litryn_raster_image_destroy(image);
    CHECK(state.live_count == 3);
    CHECK(memcmp(view.encoded, original.bytes, original.size) == 0);
    CHECK(memcmp(pixels(image), raw + 1, 4) == 0);
    litryn_raster_image_pixels_release(image, false);
    const litryn_raster_view retained = litryn_raster_image_view(image);
    CHECK(memcmp(retained.digest, view.digest, 32) == 0);
    litryn_raster_image_destroy(image);
    CHECK(state.live_count == 0 && !state.metadata_error);
    image = NULL;
    CHECK(litryn_raster_image_create(a, original.bytes, original.size, limits(), view.digest,
                                     &image, NULL) == LITRYN_OK);
    litryn_raster_image_destroy(image);
    /* Same pixels, independently different encoded bytes: identity belongs to
     * the original resource, not a re-encoding or decoded-pixel hash. */
    const specimen split = make_png(1, 1, 6, raw, sizeof(raw), true, false);
    CHECK(litryn_raster_image_create(a, split.bytes, split.size, limits(), NULL, &image, NULL) ==
          LITRYN_OK);
    const litryn_raster_view alternate = litryn_raster_image_view(image);
    CHECK(memcmp(pixels(image), raw + 1, 4) == 0);
    CHECK(memcmp(alternate.digest, view.digest, 32) != 0);
    CHECK(alternate.encoded_bytes != view.encoded_bytes);
    litryn_raster_image_destroy(image);
    const size_t mismatch_before = state.attempts;
    image = NULL;
    CHECK(litryn_raster_image_create(a, split.bytes, split.size, limits(), view.digest, &image,
                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(image == NULL && state.attempts == mismatch_before && state.live_count == 0);
    unsigned char wrong[32];
    memcpy(wrong, view.digest, sizeof(wrong));
    wrong[0] ^= 1;
    litryn_raster_image *sentinel = (litryn_raster_image *)&state;
    image = sentinel;
    const size_t before = state.attempts;
    CHECK(litryn_raster_image_create(a, original.bytes, original.size, limits(), wrong, &image,
                                     NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(image == sentinel && state.attempts == before && state.live_count == 0 &&
          !state.metadata_error);
    CHECK(litryn_raster_image_retain(NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_raster_image_destroy(NULL);
    CHECK(litryn_raster_image_view(NULL).encoded == NULL);
    puts("PASS exact immutable encoded/pixel ownership, native identity and mismatch refusal");
    return true;
}

/* The owner holds a JPEG as a PNG: told by its signature, bounded before allocation by its
 * header (encoded bytes, pixels, dimension, memory), its digest checked, why a refused one is
 * refused given, every allocation failure leaving nothing, its pixels the decoder's. */
static bool jpeg_owner(void)
{
    static const unsigned char jpeg[] = {
        255, 216, 255, 224, 0,   16,  74,  70,  73,  70,  0,   1,   1,   0,   0,   1,   0,   1,
        0,   0,   255, 219, 0,   67,  0,   16,  11,  12,  14,  12,  10,  16,  14,  13,  14,  18,
        17,  16,  19,  24,  40,  26,  24,  22,  22,  24,  49,  35,  37,  29,  40,  58,  51,  61,
        60,  57,  51,  56,  55,  64,  72,  92,  78,  64,  68,  87,  69,  55,  56,  80,  109, 81,
        87,  95,  98,  103, 104, 103, 62,  77,  113, 121, 112, 100, 120, 92,  101, 103, 99,  255,
        194, 0,   11,  8,   0,   8,   0,   8,   1,   1,   17,  0,   255, 196, 0,   20,  0,   1,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   255, 218,
        0,   8,   1,   1,   0,   0,   0,   1,   63,  255, 196, 0,   21,  16,  1,   1,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   3,   0,   255, 218, 0,   8,
        1,   1,   0,   1,   5,   2,   48,  191, 255, 196, 0,   20,  16,  1,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   255, 218, 0,   8,   1,   1,
        0,   6,   63,  2,   127, 255, 196, 0,   21,  16,  1,   1,   0,   0,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,   0,   0,   0,   97,  255, 218, 0,   8,   1,   1,   0,   1,
        63,  33,  131, 255, 218, 0,   8,   1,   1,   0,   0,   0,   16,  255, 0,   255, 196, 0,
        21,  16,  1,   1,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
        0,   49,  255, 218, 0,   8,   1,   1,   0,   1,   63,  16,  139, 255, 217};
    test_allocator_state state = {0};
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why = {LITRYN_JPEG_LIMIT,
                                 LITRYN_PDF_BOUND,
                                 LITRYN_SVG_BOUND,
                                 LITRYN_PNG_HDR,
                                 LITRYN_TIFF_FORM,
                                 LITRYN_IMAGE_COLOUR_PROFILE,
                                 true};
    CHECK(litryn_raster_image_create(test_allocator_make(&state), jpeg, sizeof(jpeg), limits(),
                                     NULL, &image, &why) == LITRYN_OK &&
          why.jpeg == LITRYN_JPEG_ADMITTED && why.pdf == LITRYN_PDF_ADMITTED);
    const litryn_raster_view view = litryn_raster_image_view(image);
    CHECK(view.format == LITRYN_RASTER_JPEG && view.width == 8 && view.height == 8 &&
          view.components == 1 && view.colour == LITRYN_JPEG_GREY && !view.inverted &&
          view.encoded_bytes == sizeof(jpeg) && !memcmp(view.encoded, jpeg, sizeof(jpeg)) &&
          view.bytes == 8 * 8 * 4 && !view.rgba && !view.outline &&
          view.peak_bytes >= view.retained_bytes + view.bytes);
    const size_t sites = state.attempts;
    CHECK(pixels(image)[3] == 255 && litryn_raster_image_view(image).rgba);
    litryn_raster_image_pixels_release(image, false);
    CHECK(!litryn_raster_image_view(image).rgba);
    unsigned char decoded_digest[32];
    CHECK(litryn_resource_digest(jpeg, sizeof(jpeg), decoded_digest) == LITRYN_OK &&
          !memcmp(decoded_digest, view.digest, 32));
    litryn_raster_image_destroy(image);
    CHECK(!state.live_count && !state.metadata_error);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        litryn_raster_image *out = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&failing), jpeg, sizeof(jpeg),
                                         limits(), NULL, &out,
                                         NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !out && !failing.live_count && !failing.metadata_error);
    }
    /* Bounds, each before allocation but memory, which the decoder meets. */
    litryn_raster_limits cap = limits();
    cap.encoded_bytes = sizeof(jpeg) - 1;
    const specimen whole = {.size = sizeof(jpeg)};
    specimen bytes = whole;
    memcpy(bytes.bytes, jpeg, sizeof(jpeg));
    CHECK(reject(bytes, cap, LITRYN_ERROR_LIMIT, true));
    cap = limits();
    cap.pixels = 63;
    CHECK(reject(bytes, cap, LITRYN_ERROR_LIMIT, true));
    cap = limits();
    cap.dimension = 7;
    CHECK(reject(bytes, cap, LITRYN_ERROR_LIMIT, true));
    cap = limits();
    cap.memory_bytes = 8 * 8 * 4 - 1;
    CHECK(reject(bytes, cap, LITRYN_ERROR_LIMIT, true));
    cap.memory_bytes = 8 * 8 * 4 + 2048;
    CHECK(reject(bytes, cap, LITRYN_ERROR_LIMIT, false));
    /* A wrong digest; a truncated stream; a profile, refused with its reason. */
    unsigned char wrong[32] = {0};
    litryn_raster_image *sentinel = (litryn_raster_image *)&state;
    litryn_raster_image *out = sentinel;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), jpeg, sizeof(jpeg), limits(), wrong,
                                     &out, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel);
    CHECK(litryn_raster_image_create(litryn_allocator_system(), jpeg, sizeof(jpeg) - 4, limits(),
                                     NULL, &out, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel && why.jpeg == LITRYN_JPEG_TRUNCATED && !why.header);
    static const unsigned char icc[] = {0xFF, 0xE2, 0,   16,  'I', 'C', 'C', '_', 'P',
                                        'R',  'O',  'F', 'I', 'L', 'E', 0,   1,   1};
    specimen profiled = {.size = sizeof(jpeg) + sizeof(icc)};
    memcpy(profiled.bytes, jpeg, 2);
    memcpy(profiled.bytes + 2, icc, sizeof(icc));
    memcpy(profiled.bytes + 2 + sizeof(icc), jpeg + 2, sizeof(jpeg) - 2);
    CHECK(litryn_raster_image_create(litryn_allocator_system(), profiled.bytes, profiled.size,
                                     limits(), NULL, &out, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel && why.jpeg == LITRYN_JPEG_PROFILE);
    puts("PASS JPEG owner: format, bounds before allocation, digest, refusal reasons, allocation "
         "failures");
    return true;
}

/* A one-page PDF with `page` added to its page dictionary and `trailer` to its trailer. */
static specimen pdf_specimen(const char *page, const char *trailer)
{
    specimen s = {0};
    char objects[3][256];
    snprintf(objects[0], sizeof(objects[0]), "<< /Type /Catalog /Pages 2 0 R >>");
    snprintf(objects[1], sizeof(objects[1]), "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    snprintf(objects[2], sizeof(objects[2]),
             "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 72] %s >>", page);
    size_t offsets[4] = {0};
    int n = snprintf((char *)s.bytes, sizeof(s.bytes), "%%PDF-1.4\n");
    for (size_t k = 0; k < 3; ++k)
    {
        offsets[k + 1] = (size_t)n;
        n += snprintf((char *)s.bytes + n, sizeof(s.bytes) - (size_t)n, "%zu 0 obj\n%s\nendobj\n",
                      k + 1, objects[k]);
    }
    const int xref = n;
    n += snprintf((char *)s.bytes + n, sizeof(s.bytes) - (size_t)n,
                  "xref\n0 4\n0000000000 65535 f \n");
    for (size_t k = 1; k <= 3; ++k)
    {
        n += snprintf((char *)s.bytes + n, sizeof(s.bytes) - (size_t)n, "%010zu 00000 n \n",
                      offsets[k]);
    }
    n += snprintf((char *)s.bytes + n, sizeof(s.bytes) - (size_t)n,
                  "trailer\n<< /Size 4 /Root 1 0 R %s >>\nstartxref\n%d\n%%%%EOF\n", trailer, xref);
    s.size = (size_t)n;
    return s;
}

/* A PDF's owner: its exact bytes and no pixels; its structure read, what a page holds left to
 * the image naming that page; bounds, digest and allocation failure. */
static bool pdf_owner(void)
{
    const specimen pdf = pdf_specimen("", "");
    test_allocator_state state = {0};
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why = {LITRYN_JPEG_LIMIT,
                                 LITRYN_PDF_BOUND,
                                 LITRYN_SVG_BOUND,
                                 LITRYN_PNG_HDR,
                                 LITRYN_TIFF_FORM,
                                 LITRYN_IMAGE_COLOUR_PROFILE,
                                 true};
    CHECK(litryn_raster_image_create(test_allocator_make(&state), pdf.bytes, pdf.size, limits(),
                                     NULL, &image, &why) == LITRYN_OK &&
          why.jpeg == LITRYN_JPEG_ADMITTED && why.pdf == LITRYN_PDF_ADMITTED);
    const litryn_raster_view view = litryn_raster_image_view(image);
    CHECK(view.format == LITRYN_RASTER_PDF && !view.rgba && !view.width && !view.height &&
          !view.components && view.encoded_bytes == pdf.size && view.image_bytes == pdf.size &&
          !memcmp(view.encoded, pdf.bytes, pdf.size));
    unsigned char digest[32];
    CHECK(litryn_resource_digest(pdf.bytes, pdf.size, digest) == LITRYN_OK &&
          !memcmp(digest, view.digest, 32));
    const size_t sites = state.attempts;
    litryn_raster_image_destroy(image);
    CHECK(!state.live_count && !state.metadata_error);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        litryn_raster_image *out = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&failing), pdf.bytes, pdf.size,
                                         limits(), NULL, &out,
                                         NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !out && !failing.live_count && !failing.metadata_error);
    }
    /* Annotations on the page are refused where an image names it, not here. */
    const specimen annotated = pdf_specimen("/Annots [1 0 R]", "");
    CHECK(litryn_raster_image_create(litryn_allocator_system(), annotated.bytes, annotated.size,
                                     limits(), NULL, &image, &why) == LITRYN_OK);
    litryn_raster_image_destroy(image);
    litryn_raster_image *sentinel = (litryn_raster_image *)&state;
    litryn_raster_image *out = sentinel;
    const specimen encrypted = pdf_specimen("", "/Encrypt << >>");
    CHECK(litryn_raster_image_create(litryn_allocator_system(), encrypted.bytes, encrypted.size,
                                     limits(), NULL, &out, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel && why.pdf == LITRYN_PDF_ENCRYPTED && why.jpeg == LITRYN_JPEG_ADMITTED);
    CHECK(litryn_raster_image_create(litryn_allocator_system(), pdf.bytes, pdf.size - 7, limits(),
                                     NULL, &out, &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel && why.pdf == LITRYN_PDF_MALFORMED);
    unsigned char wrong[32] = {0};
    CHECK(litryn_raster_image_create(litryn_allocator_system(), pdf.bytes, pdf.size, limits(),
                                     wrong, &out, NULL) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel);
    litryn_raster_limits cap = limits();
    cap.encoded_bytes = pdf.size - 1;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), pdf.bytes, pdf.size, cap, NULL,
                                     &out, NULL) == LITRYN_ERROR_LIMIT &&
          out == sentinel);
    cap = limits();
    cap.memory_bytes = 64;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), pdf.bytes, pdf.size, cap, NULL,
                                     &out, &why) == LITRYN_ERROR_LIMIT &&
          out == sentinel && why.pdf == LITRYN_PDF_BOUND);
    puts("PASS PDF owner: exact bytes, no pixels, structure refusals with reasons, page refusals "
         "left to the image, bounds, digest, allocation failures");
    return true;
}

/* An SVG's owner: its exact bytes and its drawing; refused only when it does not read or is past
 * bounds, what it holds that is not drawn left to the image naming it, its drawing then empty. */
static bool svg_owner(void)
{
    static const char svg[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" "
                              "height=\"10\"><rect width=\"4\" height=\"4\"/></svg>";
    test_allocator_state state = {0};
    litryn_raster_image *image = NULL;
    litryn_raster_refusal why = {LITRYN_JPEG_LIMIT,
                                 LITRYN_PDF_BOUND,
                                 LITRYN_SVG_BOUND,
                                 LITRYN_PNG_HDR,
                                 LITRYN_TIFF_FORM,
                                 LITRYN_IMAGE_COLOUR_PROFILE,
                                 true};
    CHECK(litryn_raster_image_create(test_allocator_make(&state), (const unsigned char *)svg,
                                     sizeof(svg) - 1, limits(), NULL, &image, &why) == LITRYN_OK &&
          why.svg == LITRYN_SVG_ADMITTED);
    const litryn_raster_view view = litryn_raster_image_view(image);
    CHECK(view.format == LITRYN_RASTER_SVG && !view.rgba && view.drawing &&
          view.drawing->item_count == 1 && view.encoded_bytes == sizeof(svg) - 1 &&
          !memcmp(view.encoded, svg, sizeof(svg) - 1));
    const size_t sites = state.attempts;
    litryn_raster_image_destroy(image);
    CHECK(!state.live_count && !state.metadata_error);
    for (size_t fail = 1; fail <= sites; ++fail)
    {
        test_allocator_state failing = {.fail_on_attempt = fail};
        litryn_raster_image *out = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&failing), (const unsigned char *)svg,
                                         sizeof(svg) - 1, limits(), NULL, &out,
                                         NULL) == LITRYN_ERROR_OUT_OF_MEMORY &&
              !out && !failing.live_count && !failing.metadata_error);
    }
    /* A run of text is kept, for its document to set; text beyond runs is left to the image. */
    static const char text[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" "
                               "height=\"10\"><text>a</text></svg>";
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)text,
                                     sizeof(text) - 1, limits(), NULL, &image, &why) == LITRYN_OK);
    const litryn_svg_drawing *run = litryn_raster_image_view(image).drawing;
    CHECK(run->item_count == 1 && run->items[0].kind == LITRYN_SVG_TEXT_RUN &&
          run->text_runs == 1 && run->items[0].text_length == 1 &&
          run->text[run->items[0].text_first] == 'a');
    litryn_raster_image_destroy(image);
    static const char path_text[] = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" "
                                    "height=\"10\"><text writing-mode=\"tb\">a</text></svg>";
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)path_text,
                                     sizeof(path_text) - 1, limits(), NULL, &image,
                                     &why) == LITRYN_OK &&
          litryn_raster_image_view(image).drawing->item_count == 0);
    litryn_raster_image_destroy(image);
    litryn_raster_image *sentinel = (litryn_raster_image *)&state;
    litryn_raster_image *out = sentinel;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)svg,
                                     sizeof(svg) - 8, limits(), NULL, &out,
                                     &why) == LITRYN_ERROR_INVALID_ARGUMENT &&
          out == sentinel && why.svg == LITRYN_SVG_MALFORMED);
    litryn_raster_limits cap = limits();
    cap.encoded_bytes = sizeof(svg) - 2;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), (const unsigned char *)svg,
                                     sizeof(svg) - 1, cap, NULL, &out,
                                     NULL) == LITRYN_ERROR_LIMIT &&
          out == sentinel);
    puts("PASS SVG owner: exact bytes and drawing, structure refusals, what is not drawn left to "
         "the image, bounds, allocation failures");
    return true;
}

typedef struct streamed
{
    unsigned char *bytes;
    size_t row_bytes;
    uint32_t rows, fail_at;
} streamed;

static litryn_result stream_row(void *user, uint32_t y, const unsigned char *rgba)
{
    streamed *s = user;
    CHECK(y == s->rows);
    if (y == s->fail_at)
    {
        return LITRYN_ERROR_LIMIT;
    }
    memcpy(s->bytes + (size_t)y * s->row_bytes, rgba, s->row_bytes);
    ++s->rows;
    return LITRYN_OK;
}

/* The pixels' oracle, for an image owner on the test allocator: its rows streamed (through one
 * row buffer while nothing holds the pixels) equal its whole decode, byte for byte, cold and kept;
 * a row's failure stops the stream; released unkept, the pixels go, kept they stay; every
 * allocation failure of a decode on demand leaves the owner as it was. */
static void on_demand(const unsigned char *bytes, size_t size, bool alpha)
{
    test_allocator_state state = {0};
    const litryn_allocator a = test_allocator_make(&state);
    litryn_raster_image *image = NULL;
    litryn_raster_limits wide = limits();
    wide.encoded_bytes = wide.pixels = wide.memory_bytes = SIZE_MAX;
    wide.dimension = UINT32_MAX;
    CHECK(litryn_raster_image_create(a, bytes, size, wide, NULL, &image, NULL) == LITRYN_OK);
    const litryn_raster_view view = litryn_raster_image_view(image);
    CHECK(!view.rgba && view.bytes == (size_t)view.width * view.height * 4);
    CHECK(alpha == (view.outline != NULL));
    streamed s = {.row_bytes = (size_t)view.width * 4, .fail_at = UINT32_MAX};
    const litryn_allocator system = litryn_allocator_system();
    CHECK(litryn_allocate(system, view.bytes, 1, (void **)&s.bytes) == LITRYN_OK);
    const size_t before = state.live_count;
    CHECK(litryn_raster_image_rows(image, stream_row, &s) == LITRYN_OK && s.rows == view.height);
    CHECK(state.live_count == before && !litryn_raster_image_view(image).rgba);
    const unsigned char *whole = pixels(image);
    CHECK(!memcmp(whole, s.bytes, view.bytes));
    /* Only now do the pixels count against the owner. */
    CHECK(litryn_raster_image_view(image).retained_bytes >= view.retained_bytes + view.bytes);
    if (alpha)
    {
        /* The outline is the rows' own: the first and one past the last column not clear. */
        for (uint32_t y = 0; y < view.height; ++y)
        {
            uint32_t first = 0, end = 0;
            for (uint32_t x = 0; x < view.width; ++x)
            {
                if (whole[((size_t)y * view.width + x) * 4 + 3])
                {
                    first = end ? first : x;
                    end = x + 1;
                }
            }
            CHECK(view.outline[2 * y] == first && view.outline[2 * y + 1] == end);
        }
    }
    /* Streamed while held, from the held pixels; a failing row stops it. */
    memset(s.bytes, 0, view.bytes);
    s.rows = 0;
    CHECK(litryn_raster_image_rows(image, stream_row, &s) == LITRYN_OK &&
          !memcmp(whole, s.bytes, view.bytes));
    litryn_raster_image_pixels_release(image, false);
    CHECK(!litryn_raster_image_view(image).rgba && state.live_count == before);
    s.rows = 0;
    s.fail_at = view.height / 2;
    CHECK(litryn_raster_image_rows(image, stream_row, &s) == LITRYN_ERROR_LIMIT &&
          s.rows == view.height / 2 && state.live_count == before);
    /* Cold again, then kept. */
    const unsigned char *cold = pixels(image);
    CHECK(!memcmp(cold, s.bytes, (size_t)(view.height / 2) * s.row_bytes));
    litryn_raster_image_pixels_release(image, true);
    CHECK(litryn_raster_image_view(image).rgba == cold && state.live_count == before + 1);
    CHECK(pixels(image) == cold);
    litryn_raster_image_pixels_release(image, false);
    CHECK(litryn_raster_image_view(image).rgba == cold);
    litryn_raster_image_destroy(image);
    CHECK(!state.live_count && !state.metadata_error);
    /* Every allocation of a decode on demand failing, the owner unchanged and usable after. */
    for (size_t fail = 1;; ++fail)
    {
        test_allocator_state failing = {0};
        image = NULL;
        CHECK(litryn_raster_image_create(test_allocator_make(&failing), bytes, size, wide, NULL,
                                         &image, NULL) == LITRYN_OK);
        const size_t held = failing.live_count;
        failing.fail_on_attempt = failing.attempts + fail;
        const unsigned char *rgba = NULL;
        const litryn_result r = litryn_raster_image_pixels(image, &rgba);
        if (r == LITRYN_OK)
        {
            litryn_raster_image_destroy(image);
            CHECK(!failing.live_count);
            break;
        }
        CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !rgba && failing.live_count == held &&
              !litryn_raster_image_view(image).rgba);
        failing.fail_on_attempt = 0;
        CHECK(!memcmp(pixels(image), s.bytes, (size_t)(view.height / 2) * s.row_bytes));
        litryn_raster_image_destroy(image);
        CHECK(!failing.live_count && !failing.metadata_error);
    }
    litryn_deallocate(system, s.bytes, view.bytes, 1);
}

static bool transparent(const unsigned char *bytes, size_t size)
{
    litryn_png_header header;
    CHECK(litryn_png_header_read(bytes, size, &header) == LITRYN_OK);
    return header.transparent;
}

static bool pixels_on_demand(void)
{
    size_t count = 0;
    for (size_t i = 0; i < sizeof(png_seeds) / sizeof(png_seeds[0]); ++i, ++count)
    {
        on_demand(png_seeds[i].bytes, png_seeds[i].size,
                  transparent(png_seeds[i].bytes, png_seeds[i].size));
    }
    const unsigned char rgb[] = {0, 10, 20, 30, 50, 60, 70, 0, 20, 30, 40, 60, 70, 80};
    const specimen opaque = make_png(2, 2, 2, rgb, sizeof(rgb), false, false);
    on_demand(opaque.bytes, opaque.size, false);
    for (size_t i = 0; i < sizeof(jpeg_fixtures) / sizeof(jpeg_fixtures[0]); ++i, ++count)
    {
        on_demand(jpeg_fixtures[i].bytes, jpeg_fixtures[i].size, false);
    }
    /* The PNG's outline: a clear pixel ends its row's, a row clear throughout has none. */
    const unsigned char rgba[] = {0, 1, 2, 3, 255, 1, 2, 3, 0, 1, 2, 3, 9,
                                  0, 0, 0, 0, 0,   0, 0, 0, 0, 0, 0, 0, 0};
    const specimen holes = make_png(3, 2, 6, rgba, sizeof(rgba), false, false);
    litryn_raster_image *image = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), holes.bytes, holes.size, limits(),
                                     NULL, &image, NULL) == LITRYN_OK);
    const uint32_t *outline = litryn_raster_image_view(image).outline;
    CHECK(outline && outline[0] == 0 && outline[1] == 3 && outline[2] == 0 && outline[3] == 0);
    litryn_raster_image_destroy(image);
    printf("PASS pixels on demand: %zu files streamed equal to whole, cold and kept, the alpha "
           "outline traced, allocation failures leaving the owner\n",
           count + 1);
    return true;
}

/* Production's allowance: none. */
static litryn_raster_limits unbounded(void)
{
    return (litryn_raster_limits){SIZE_MAX, SIZE_MAX, SIZE_MAX, UINT32_MAX};
}

/* Each PNG form fixture (tests/png/make_fixtures.py) decodes to the pixels that script computes
 * by PNG's own rules, independently of libpng: depths below 8 scaled, 16 bits rounded to
 * v * 255 / 65535 (0x00FF, where scaling and stripping differ, is 1), palettes looked up, tRNS
 * matched on the stored samples (two 16-bit values that round alike, one transparent). */
static bool forms(void)
{
    static const struct
    {
        const char *name;
        uint32_t width, height;
        const char *digest;
    } expected[] = {
        {"grey1.png", 7, 5, "4bc0ad53d07fd450d944ece90ba80362439c3d7626d470217dfca337bb408f0e"},
        {"grey2.png", 7, 5, "daef520976b6c8f54b821b166a323122c0a2ec64606658fedabfe575ed1653a9"},
        {"grey4.png", 7, 5, "bab101f06b2e8704b55d9972f7151bc2a56a37e1a233e44a8f2c572551730eb0"},
        {"grey8.png", 7, 5, "d8b4ea32d0a6a7f6271357a7cc0b96683ebb10da7ba3c300d168198742020901"},
        {"grey16.png", 7, 5, "ca53ca5850451c17cba652cf5ae226071677df64753742df71bb526a2b2c4f43"},
        {"grey16-trns.png", 7, 5,
         "66f3fa9d12ca6d95ea078fd5601d777f4ddf035e1a14d329e4e8373b85acd841"},
        {"grey8-trns.png", 7, 5,
         "0748598f3a2f28c2e1189b68187522c40674d9a283edc9540c73a3ed0824e127"},
        {"grey-alpha8.png", 7, 5,
         "2f27ead005e95c7cb1bc4fe6143b35bad8c05d32271a4f2aae1e5cf656be905d"},
        {"grey-alpha16.png", 7, 5,
         "788a5ff23a99ca56ff1724ad50cfed3ffcff9da61726c58ef0000fa67fbc8eda"},
        {"rgb8.png", 7, 5, "7072c48112a3a9fce35ab1a6c80bfa748b8ee1e3054e4e06734c719ffeac97f9"},
        {"rgba8.png", 7, 5, "d7689ffb94d49cd4bae782130df3276cd690f3247c8bf47719a75befb0391904"},
        {"rgb16.png", 7, 5, "3df932c44e45f8ece10bba0fd59409917149b1bb44ef4789eb2a4f73c38a8201"},
        {"rgba16.png", 7, 5, "9b70d20cd6f82162576d7b2bed7fa85c21195d04e8ffb64c43a8aeb716690390"},
        {"rgb8-trns.png", 7, 5, "054950d37ccf4c809fa333175b75fa139167cdbf2b214306fb324c105b934f13"},
        {"rgb16-trns.png", 7, 5,
         "cb159b70411083bf457fcfe7e5b6c18b7d259636fcef16266bd9043e1c974e9a"},
        {"palette1.png", 7, 5, "3979531238ee6aa24aa1d4d57ad64b38b8052f31527b0d70280d9aae2d371c73"},
        {"palette2.png", 7, 5, "1f9166ba72ede897dfd71f38abc9d132dee4c15353a3c7775b55917a7f2b4fd0"},
        {"palette4.png", 7, 5, "307f74b83ebd8ca578d764217be357810d0db379dd9f0cff07a401da6e9dc3a9"},
        {"palette8.png", 7, 5, "6ccae905f8cbbff9b2571ff30dc846b442b1cfa1354566cbaecb04b969586bbc"},
        {"palette2-adam7.png", 7, 5,
         "1f9166ba72ede897dfd71f38abc9d132dee4c15353a3c7775b55917a7f2b4fd0"},
        {"palette8-trns.png", 7, 5,
         "0160ce2ae386b5f8302d27e7ac0874e3c2ab013c82be23df3039fdb6f7162ec7"},
    };

    for (size_t k = 0; k < sizeof(expected) / sizeof(expected[0]); ++k)
    {
        const png_seed *seed = NULL;
        for (size_t i = 0; i < sizeof(png_seeds) / sizeof(png_seeds[0]) && !seed; ++i)
        {
            seed = !strcmp(png_seeds[i].name, expected[k].name) ? &png_seeds[i] : NULL;
        }
        CHECK(seed);
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), seed->bytes, seed->size,
                                         unbounded(), NULL, &image, NULL) == LITRYN_OK);
        const litryn_raster_view view = litryn_raster_image_view(image);
        CHECK(view.width == expected[k].width && view.height == expected[k].height);
        /* An outline exactly for the forms with transparency: alpha or tRNS. */
        const bool clear = strstr(expected[k].name, "trns") || strstr(expected[k].name, "alpha") ||
                           strstr(expected[k].name, "rgba");
        CHECK((view.outline != NULL) == clear);
        unsigned char digest[32];
        CHECK(litryn_resource_digest(pixels(image), view.bytes, digest) == LITRYN_OK);
        if (!digest_equal(digest, expected[k].digest))
        {
            fprintf(stderr, "form %s decodes otherwise\n", expected[k].name);
            CHECK(false);
        }
        litryn_raster_image_destroy(image);
    }
    printf("PASS %zu PNG forms decode to the pixels PNG's own rules give\n",
           sizeof(expected) / sizeof(expected[0]));
    return true;
}

/* `good` with a chunk inserted at `at`, its CRC made. */
static specimen inserted(const specimen *good, size_t at, const char *type,
                         const unsigned char *data, size_t length)
{
    specimen s = {.size = at};
    memcpy(s.bytes, good->bytes, at);
    chunk(&s, type, data, length);
    memcpy(s.bytes + s.size, good->bytes + at, good->size - at);
    s.size += good->size - at;
    return s;
}

/* Chunks that do not change how a picture looks are read for nothing, whatever they hold, before
 * the data or after it: the same pixels as without them. libpng never sees them, so none can
 * warn (every libpng warning refuses). */
static bool ancillary(void)
{
    const unsigned char rgba[] = {0, 255, 0,  0,  255, 0,  128, 255, 0,
                                  0, 12,  34, 56, 78,  90, 87,  65,  43};
    const specimen plain = make_png(2, 2, 6, rgba, sizeof(rgba), false, false);
    litryn_raster_image *reference = NULL;
    CHECK(litryn_raster_image_create(litryn_allocator_system(), plain.bytes, plain.size,
                                     unbounded(), NULL, &reference, NULL) == LITRYN_OK);
    const unsigned char *want = pixels(reference);
    static const char *const types[] = {"tEXt", "zTXt", "iTXt", "tIME", "bKGD", "sBIT",
                                        "hIST", "sPLT", "oFFs", "pCAL", "sCAL", "sTER",
                                        "mDCV", "cLLI", "eXIf", "dSIG", "abCd"};
    /* Not text, not a time, not a colour: bytes no such chunk holds. */
    static const unsigned char garbage[13] = {0xff, 0, 0x80, 0x7f, 1, 2, 3, 0, 0, 0xfe, 9, 0, 0xff};
    static const unsigned char intent[1] = {2};
    size_t admitted = 0;
    for (size_t k = 0; k < sizeof(types) / sizeof(types[0]); ++k)
    {
        for (unsigned after = 0; after < 2; ++after)
        {
            /* Beside an sRGB, which states the colours whatever else does. */
            specimen base = inserted(&plain, 33, "sRGB", intent, 1);
            const size_t at = after ? base.size - 12 : 33;
            const specimen s = inserted(&base, at, types[k], garbage, sizeof(garbage));
            litryn_raster_image *image = NULL;
            litryn_raster_refusal why;
            CHECK(litryn_raster_image_create(litryn_allocator_system(), s.bytes, s.size,
                                             unbounded(), NULL, &image, &why) == LITRYN_OK);
            CHECK(!memcmp(pixels(image), want, 16));
            litryn_raster_image_destroy(image);
            ++admitted;
        }
    }
    /* No ceiling on what is read for nothing: one 9 MB chunk (past libpng's default 8 MB chunk
     * allowance) and 2000 chunks (past its default cache of 1000), the same pixels. */
    const size_t big = 9u * 1000u * 1000u;
    const size_t total = plain.size + big + 12 + 2000 * 16;
    unsigned char *bytes = NULL;
    CHECK(litryn_allocate(litryn_allocator_system(), total, 1, (void **)&bytes) == LITRYN_OK);
    for (unsigned many = 0; many < 2; ++many)
    {
        size_t n = 33;
        memcpy(bytes, plain.bytes, n);
        const size_t chunks = many ? 2000 : 1;
        const size_t length = many ? 4 : big;
        for (size_t c = 0; c < chunks; ++c)
        {
            put32(bytes + n, (uint32_t)length);
            memcpy(bytes + n + 4, "tEXt", 4);
            memset(bytes + n + 8, 'a', length);
            bytes[n + 8 + 1] = 0; /* "a\0" then text. */
            put32(bytes + n + 8 + length, crc(bytes + n + 4, length + 4));
            n += length + 12;
        }
        memcpy(bytes + n, plain.bytes + 33, plain.size - 33);
        n += plain.size - 33;
        litryn_raster_image *image = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), bytes, n, unbounded(), NULL,
                                         &image, NULL) == LITRYN_OK);
        CHECK(!memcmp(pixels(image), want, 16));
        litryn_raster_image_destroy(image);
        admitted += chunks;
    }
    litryn_deallocate(litryn_allocator_system(), bytes, total, 1);
    litryn_raster_image_destroy(reference);
    printf("PASS %zu ancillary chunks of garbage, before and after the data, one of 9 MB and 2000 "
           "together, read for nothing\n",
           admitted);
    return true;
}

/* A 1-bit palette image's 3-entry PLTE is cut to the 2 entries its depth indexes, by libpng and
 * the profile alike: a 2-byte tRNS reads, a 3-byte one does not, in both. */
static bool palette_cut(void)
{
    const unsigned char raw[] = {0, 0x40}; /* Pixels 0 and 1. */
    specimen base = make_png(2, 1, 3, raw, sizeof(raw), false, false);
    base.bytes[24] = 1;
    put32(base.bytes + 29, crc(base.bytes + 12, 17));
    static const unsigned char entries[9] = {10, 20, 30, 40, 50, 60, 70, 80, 90};
    const specimen paletted = inserted(&base, 33, "PLTE", entries, 9);
    static const unsigned char alpha[3] = {0, 128, 255};
    for (size_t n = 2; n <= 3; ++n)
    {
        const specimen s = inserted(&paletted, 33 + 21, "tRNS", alpha, n);
        litryn_png_refusal profile;
        const litryn_result read = litryn_png_profile_read(s.bytes, s.size, &profile);
        litryn_raster_image *image = NULL;
        const litryn_result made = litryn_raster_image_create(
            litryn_allocator_system(), s.bytes, s.size, unbounded(), NULL, &image, NULL);
        CHECK(n == 2 ? read == LITRYN_OK && made == LITRYN_OK
                     : read != LITRYN_OK && made != LITRYN_OK);
        if (image)
        {
            static const unsigned char want[8] = {10, 20, 30, 0, 40, 50, 60, 128};
            CHECK(!memcmp(pixels(image), want, 8));
        }
        litryn_raster_image_destroy(image);
    }
    puts("PASS a palette longer than its depth indexes is cut alike by libpng and the profile");
    return true;
}

/* Adam7 at every size from 1 to 9 on each side (some passes empty): the test's own interlacing
 * of a picture decodes to the same pixels as the picture stored in rows, cold, streamed and
 * traced alike. */
static bool interlaced(void)
{
    static const uint32_t pass[7][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                        {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
    size_t sizes = 0;
    for (uint32_t w = 1; w <= 9; ++w)
    {
        for (uint32_t h = 1; h <= 9; ++h)
        {
            unsigned char picture[9 * 9 * 4];
            for (size_t i = 0; i < (size_t)w * h * 4; ++i)
            {
                picture[i] = (unsigned char)(i * 37 + w * 11 + h * 5);
            }
            for (size_t i = 3; i < (size_t)w * h * 4; i += 16)
            {
                picture[i] = 0; /* Some clear pixels, for the outline. */
            }
            unsigned char rows[9 * (1 + 9 * 4)];
            size_t length = 0;
            for (uint32_t y = 0; y < h; ++y)
            {
                rows[length++] = 0;
                memcpy(rows + length, picture + (size_t)y * w * 4, (size_t)w * 4);
                length += (size_t)w * 4;
            }
            const specimen plain = make_png(w, h, 6, rows, length, false, false);
            unsigned char interlace[2048];
            size_t n = 0;
            for (unsigned p = 0; p < 7; ++p)
            {
                if (pass[p][0] >= w || pass[p][1] >= h)
                {
                    continue; /* An empty pass has no rows, not even filter bytes. */
                }
                for (uint32_t y = pass[p][1]; y < h; y += pass[p][3])
                {
                    interlace[n++] = 0;
                    for (uint32_t x = pass[p][0]; x < w; x += pass[p][2])
                    {
                        memcpy(interlace + n, picture + ((size_t)y * w + x) * 4, 4);
                        n += 4;
                    }
                }
            }
            specimen adam7 = make_png(w, h, 6, interlace, n, false, false);
            adam7.bytes[28] = 1;
            put32(adam7.bytes + 29, crc(adam7.bytes + 12, 17));
            litryn_raster_image *a = NULL, *b = NULL;
            CHECK(litryn_raster_image_create(litryn_allocator_system(), plain.bytes, plain.size,
                                             unbounded(), NULL, &a, NULL) == LITRYN_OK);
            CHECK(litryn_raster_image_create(litryn_allocator_system(), adam7.bytes, adam7.size,
                                             unbounded(), NULL, &b, NULL) == LITRYN_OK);
            CHECK(!memcmp(pixels(a), picture, (size_t)w * h * 4));
            CHECK(!memcmp(pixels(b), picture, (size_t)w * h * 4));
            CHECK(!memcmp(litryn_raster_image_view(a).outline, litryn_raster_image_view(b).outline,
                          (size_t)h * 2 * sizeof(uint32_t)));
            litryn_raster_image_destroy(a);
            litryn_raster_image_destroy(b);
            on_demand(adam7.bytes, adam7.size, true);
            ++sizes;
        }
    }
    printf("PASS Adam7 at %zu sizes equal to its rows, streamed and traced alike\n", sizes);
    return true;
}

/* The picture as shown: stored pixel (x, y) of a w by h picture at its place under EXIF
 * orientation `o`, worked out independently of the decoder, from the turns' definitions. */
static void shown_place(unsigned o, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t *sx,
                        uint32_t *sy)
{
    switch (o)
    {
        case 2: /* Mirrored left to right. */
            *sx = w - 1 - x, *sy = y;
            break;
        case 3: /* Turned a half. */
            *sx = w - 1 - x, *sy = h - 1 - y;
            break;
        case 4: /* Mirrored top to bottom. */
            *sx = x, *sy = h - 1 - y;
            break;
        case 5: /* Transposed. */
            *sx = y, *sy = x;
            break;
        case 6: /* Turned a quarter clockwise. */
            *sx = h - 1 - y, *sy = x;
            break;
        case 7: /* Transposed the other way. */
            *sx = h - 1 - y, *sy = w - 1 - x;
            break;
        case 8: /* Turned a quarter anticlockwise. */
            *sx = y, *sy = w - 1 - x;
            break;
        default:
            *sx = x, *sy = y;
            break;
    }
}

/* A PNG with an EXIF orientation keeps its stored pixels, and its outline is that of the picture
 * as shown: turned, every orientation at every size to 5 by 5. */
static bool oriented(void)
{
    size_t cases = 0;
    for (unsigned o = 1; o <= 8; ++o)
    {
        for (uint32_t w = 1; w <= 5; ++w)
        {
            for (uint32_t h = 1; h <= 5; ++h)
            {
                unsigned char picture[5 * 5 * 4];
                for (size_t i = 0; i < (size_t)w * h * 4; ++i)
                {
                    picture[i] = (unsigned char)(i * 29 + w * 7 + h * 3 + o);
                }
                for (size_t i = 3; i < (size_t)w * h * 4; i += 4)
                {
                    picture[i] = (i * 7 + w + o) % 3 ? picture[i] : 0;
                }
                unsigned char rows[5 * (1 + 5 * 4)];
                size_t length = 0;
                for (uint32_t y = 0; y < h; ++y)
                {
                    rows[length++] = 0;
                    memcpy(rows + length, picture + (size_t)y * w * 4, (size_t)w * 4);
                    length += (size_t)w * 4;
                }
                const specimen plain = make_png(w, h, 6, rows, length, false, false);
                unsigned char exif[26] = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0,
                                          3,   0,   0, 0,  1, 0, 0, 0, 0, 0, 0,    0,    0};
                exif[19] = (unsigned char)o;
                const specimen s = inserted(&plain, 33, "eXIf", exif, sizeof(exif));
                litryn_raster_image *image = NULL;
                CHECK(litryn_raster_image_create(litryn_allocator_system(), s.bytes, s.size,
                                                 unbounded(), NULL, &image, NULL) == LITRYN_OK);
                const litryn_raster_view view = litryn_raster_image_view(image);
                CHECK(view.image_colour.orientation == o && view.width == w && view.height == h);
                CHECK(!memcmp(pixels(image), picture, (size_t)w * h * 4));
                litryn_raster_image_pixels_release(image, false);
                /* The shown picture's alpha, then its rows' spans. */
                const uint32_t sw = o >= 5 ? h : w, sh = o >= 5 ? w : h;
                unsigned char alpha[25];
                for (uint32_t y = 0; y < h; ++y)
                {
                    for (uint32_t x = 0; x < w; ++x)
                    {
                        uint32_t sx, sy;
                        shown_place(o, w, h, x, y, &sx, &sy);
                        CHECK(sx < sw && sy < sh);
                        alpha[sy * sw + sx] = picture[((size_t)y * w + x) * 4 + 3];
                    }
                }
                for (uint32_t y = 0; y < sh; ++y)
                {
                    uint32_t first = 0, end = 0;
                    for (uint32_t x = 0; x < sw; ++x)
                    {
                        if (alpha[y * sw + x])
                        {
                            first = end ? first : x;
                            end = x + 1;
                        }
                    }
                    CHECK(view.outline && view.outline[2 * y] == first &&
                          view.outline[2 * y + 1] == end);
                }
                litryn_raster_image_destroy(image);
                ++cases;
            }
        }
    }
    printf("PASS %zu oriented PNGs keep their pixels and trace the outline as shown\n", cases);
    return true;
}

/* A TIFF's owner (tiff.h through the provider): its pixels the core decoder's as RGBA, streamed
 * rows equal to them, its preview a PNG the provider itself admits whose pixels are the TIFF's
 * exactly (libpng as the PNG writer's oracle), with an iCCP carrying the profile; a TIFF with
 * alpha traces the outline its pixels give and is not opaque; a refused file gives the core
 * reader's reason; every allocation failure leaves nothing. */
typedef struct tiff_collect
{
    const litryn_tiff_header *h;
    unsigned char *rgba;
} tiff_collect;

static litryn_result tiff_collect_row(void *user, uint32_t y, const unsigned char *samples)
{
    tiff_collect *c = user;
    litryn_tiff_rgba(c->h, samples, c->rgba + (size_t)y * c->h->width * 4);
    return LITRYN_OK;
}

static litryn_result rows_compare(void *user, uint32_t y, const unsigned char *rgba)
{
    const litryn_raster_view *view = user;
    CHECK(!memcmp(rgba, view->rgba + (size_t)y * view->width * 4, (size_t)view->width * 4));
    return LITRYN_OK;
}

static bool tiff_owner(void)
{
    const litryn_raster_limits tiff_limits = {.encoded_bytes = SIZE_MAX,
                                              .pixels = SIZE_MAX,
                                              .memory_bytes = SIZE_MAX,
                                              .dimension = UINT32_MAX};
    size_t admitted = 0, profiled = 0, masked = 0;
    for (size_t i = 0; i < sizeof(tiff_fixtures) / sizeof(tiff_fixtures[0]); ++i)
    {
        const tiff_fixture *f = &tiff_fixtures[i];
        litryn_tiff_header h;
        litryn_raster_refusal why;
        litryn_raster_image *image = NULL;
        test_allocator_state state = {0};
        const litryn_result made = litryn_raster_image_create(
            test_allocator_make(&state), f->bytes, f->size, tiff_limits, NULL, &image, &why);
        if (litryn_tiff_header_read(f->bytes, f->size, &h) != LITRYN_OK)
        {
            CHECK(made == LITRYN_ERROR_INVALID_ARGUMENT && why.tiff == h.refusal && why.header &&
                  !state.live_count);
            continue;
        }
        CHECK(made == LITRYN_OK && why.tiff == LITRYN_TIFF_ADMITTED);
        const size_t sites = state.attempts; /* Admission's own allocations. */
        ++admitted;
        const litryn_raster_view view = litryn_raster_image_view(image);
        CHECK(view.format == LITRYN_RASTER_TIFF && view.width == h.width &&
              view.height == h.height && view.components == h.colours && !view.rgba &&
              view.preview && view.preview_bytes && view.image_bytes == f->size &&
              (h.alpha ? view.outline != NULL : view.outline == NULL));
        /* The core decoder's rows as RGBA. */
        unsigned char *expected = malloc(view.bytes);
        CHECK(expected);
        tiff_collect c = {&h, expected};
        size_t peak = 0;
        CHECK(litryn_tiff_decode(litryn_allocator_system(), f->bytes, f->size, &h, SIZE_MAX,
                                 tiff_collect_row, &c, &peak, NULL) == LITRYN_OK);
        const unsigned char *rgba = NULL;
        CHECK(litryn_raster_image_pixels(image, &rgba) == LITRYN_OK &&
              !memcmp(rgba, expected, view.bytes));
        const litryn_raster_view held = litryn_raster_image_view(image);
        bool opaque = true;
        for (size_t k = 3; k < view.bytes; k += 4)
        {
            opaque = opaque && rgba[k] == 255;
        }
        CHECK(held.opaque == opaque);
        masked += !opaque;
        CHECK(litryn_raster_image_rows(image, rows_compare, (void *)&held) == LITRYN_OK);
        litryn_raster_image_pixels_release(image, false);
        /* Unheld, the rows stream through one band and still equal the pixels. */
        const litryn_raster_view whole = {.rgba = expected, .width = view.width};
        CHECK(litryn_raster_image_rows(image, rows_compare, (void *)&whole) == LITRYN_OK);
        /* The preview: a PNG the provider admits, the same pixels, the TIFF's profile in it. */
        litryn_raster_image *preview = NULL;
        CHECK(litryn_raster_image_create(litryn_allocator_system(), view.preview,
                                         view.preview_bytes, tiff_limits, NULL, &preview,
                                         NULL) == LITRYN_OK);
        const litryn_raster_view shown = litryn_raster_image_view(preview);
        const unsigned char *png = NULL;
        CHECK(shown.format == LITRYN_RASTER_PNG && shown.width == view.width &&
              shown.height == view.height &&
              litryn_raster_image_pixels(preview, &png) == LITRYN_OK &&
              !memcmp(png, expected, view.bytes));
        /* A grey or RGB profile rides in the preview's iCCP; a CMYK one has no place in a PNG,
         * whose pixels are already the RGB the TIFF is shown as (PDF carries it). */
        if (h.colours == 4)
        {
            CHECK(shown.image_colour.space == LITRYN_IMAGE_DEVICE);
        }
        else
        {
            CHECK(shown.image_colour.space == view.image_colour.space &&
                  shown.image_colour.profile_bytes == view.image_colour.profile_bytes);
        }
        profiled += view.image_colour.space == LITRYN_IMAGE_ICC;
        if (h.alpha && h.orientation == 1)
        {
            CHECK(shown.outline &&
                  !memcmp(shown.outline, view.outline, (size_t)view.height * 2 * sizeof(uint32_t)));
        }
        litryn_raster_image_pixels_release(preview, false);
        litryn_raster_image_destroy(preview);
        free(expected);
        litryn_raster_image_destroy(image);
        CHECK(!state.live_count && !state.metadata_error);
        /* Every allocation admission makes fails it: OUT_OF_MEMORY, nothing left. */
        for (size_t fail = 1; fail <= sites; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            litryn_raster_image *partial = NULL;
            const litryn_result r =
                litryn_raster_image_create(test_allocator_make(&failing), f->bytes, f->size,
                                           tiff_limits, NULL, &partial, NULL);
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && !partial);
            litryn_raster_image_destroy(partial);
            CHECK(!failing.live_count && !failing.metadata_error);
        }
    }
    CHECK(admitted >= 18 && profiled == 2 && masked >= 4);
    return true;
}

int main(void)
{
    if (!digest_vectors() || !immutable_resource() || !pixels_and_allocators() || !filters() ||
        !invalid_and_limits() || !physical_resolution() || !jpeg_owner() || !pdf_owner() ||
        !svg_owner() || !pixels_on_demand() || !forms() || !ancillary() || !interlaced() ||
        !palette_cut() || !oriented() || !tiff_owner())
    {
        return 1;
    }
    puts("PASS bounded native PNG decoder; TIFF owners and their previews");
    return 0;
}
