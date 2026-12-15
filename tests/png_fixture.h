#ifndef LITRYN_TEST_PNG_FIXTURE_H
#define LITRYN_TEST_PNG_FIXTURE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Header-only PNG bytes for tests that need an image's size and never its pixels: the signature,
 * IHDR, an optional pHYs (`unit` 1 for metres, 0 for an aspect; 2 for none), and an empty IDAT and
 * IEND. CRCs are zero: the graph reads headers only, and no decoder ever sees these bytes. */
enum
{
    PNG_FIXTURE_BYTES = 8 + 25 + 21 + 12 + 12
};

static void png_fixture_put32(unsigned char *p, uint32_t n)
{
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static size_t png_fixture_chunk(unsigned char *at, const char *type, const unsigned char *data,
                                uint32_t length)
{
    png_fixture_put32(at, length);
    memcpy(at + 4, type, 4);
    if (length)
    {
        memcpy(at + 8, data, length);
    }
    memset(at + 8 + length, 0, 4);
    return (size_t)length + 12;
}

static size_t png_fixture(uint32_t width, uint32_t height, uint32_t x_per_unit, uint32_t y_per_unit,
                          unsigned unit, unsigned char out[PNG_FIXTURE_BYTES])
{
    static const unsigned char signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    memcpy(out, signature, 8);
    size_t used = 8;
    unsigned char header[13] = {0};
    png_fixture_put32(header, width);
    png_fixture_put32(header + 4, height);
    header[8] = 8;
    header[9] = 6;
    used += png_fixture_chunk(out + used, "IHDR", header, 13);
    if (unit <= 1)
    {
        unsigned char physical[9];
        png_fixture_put32(physical, x_per_unit);
        png_fixture_put32(physical + 4, y_per_unit);
        physical[8] = (unsigned char)unit;
        used += png_fixture_chunk(out + used, "pHYs", physical, 9);
    }
    used += png_fixture_chunk(out + used, "IDAT", NULL, 0);
    used += png_fixture_chunk(out + used, "IEND", NULL, 0);
    return used;
}

#endif
