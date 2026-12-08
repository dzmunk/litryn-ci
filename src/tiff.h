#ifndef LITRYN_TIFF_H
#define LITRYN_TIFF_H

#include "exif.h"
#include "litryn/allocator.h"
#include "litryn/result.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Baseline TIFF (TIFF 6.0) as an image's file: a closed profile, read without trust implication,
 * file access or colour conversion. Its first image (IFD0) is read; later pages of a multi-page
 * file are not. Admitted: grey (either polarity), RGB and CMYK (Separated, InkSet CMYK) samples of
 * 8 or 16 unsigned bits, with or without alpha (the first extra sample, associated or not; other
 * extra samples are not shown), in strips or tiles, chunky or planar, uncompressed, LZW, Deflate
 * (8 and 32946) or PackBits, LZW and Deflate with horizontal differencing (Predictor 2), in
 * either byte order. EXIF's orientation and resolution (exif.h) and an ICC profile (tag 34675)
 * are read from IFD0. */

typedef enum litryn_tiff_refusal
{
    LITRYN_TIFF_ADMITTED,
    /* Its header, IFD or a tag this reads does not: a type, count or value out of its place, a
     * required tag missing, a strip or tile layout that does not cover the picture. */
    LITRYN_TIFF_MALFORMED,
    /* Its bytes end before something IFD0 names: the IFD, a value, a strip or tile. */
    LITRYN_TIFF_TRUNCATED,
    /* A strip's or tile's data does not decode to its rows: an LZW code, a Deflate stream or a
     * PackBits run that does not read, data that ends too soon, or a count that could not make
     * its rows by its compression's greatest ratio. */
    LITRYN_TIFF_DAMAGED,
    LITRYN_TIFF_JPEG,        /* JPEG compression (6 or 7): JPEG data inside a TIFF. */
    LITRYN_TIFF_COMPRESSION, /* Another compression: CCITT, LZMA, ZSTD, WebP, old-style LZW. */
    /* A form this does not read: BigTIFF, a palette, bilevel or other depths than 8 and 16,
     * floating-point or signed samples, YCbCr, CIELab and other photometrics, an ink set other
     * than CMYK, FillOrder 2, floating-point prediction. */
    LITRYN_TIFF_FORM,
    LITRYN_TIFF_LIMIT /* Past the decoder's memory bound (decoding only). */
} litryn_tiff_refusal;

typedef struct litryn_tiff_header
{
    uint32_t width, height;
    unsigned colours; /* 1 grey, 3 RGB, 4 CMYK. */
    unsigned depth;   /* 8 or 16 bits a sample. */
    bool alpha;       /* The first extra sample is alpha, */
    bool associated;  /* premultiplied by it (ExtraSamples 1); stored straight otherwise (2). */
    bool min_is_white;
    bool little;          /* Byte order II. */
    unsigned samples;     /* Per pixel as stored, extra samples included. */
    bool planar;          /* PlanarConfiguration 2: each sample in its own strips or tiles. */
    unsigned compression; /* 1, 5, 8 (32946 read as 8) or 32773. */
    unsigned predictor;   /* 1, or 2 with LZW and Deflate. */
    bool tiled;
    /* A tile's size, or a strip's (the width, and RowsPerStrip up to the height); chunks across
     * and down; each plane's chunks follow the previous plane's. */
    uint32_t chunk_width, chunk_height, across, down;
    size_t chunks;
    /* The offsets' and byte counts' arrays: where each starts in the bytes and whether its
     * values are SHORTs (else LONGs). */
    size_t offsets, counts;
    bool offsets_short, counts_short;
    unsigned orientation;               /* EXIF's (exif.h), 1 when none is stated. */
    litryn_image_resolution resolution; /* XResolution and YResolution; unit 0 when none. */
    size_t profile, profile_length;     /* An ICC profile; length 0 when none. */
    size_t extent; /* One past the last byte this reads: a cut short of it refuses. */
    litryn_tiff_refusal refusal;
} litryn_tiff_header;

/* Whether bytes begin as a TIFF or BigTIFF: II or MM, then 42 or 43. */
bool litryn_tiff_signature(const unsigned char *bytes, size_t count);

/* Reads the header and IFD0 without allocation or decompression: every tag above, each strip's
 * or tile's place inside the bytes, and its byte count against its compression's greatest ratio
 * (uncompressed at least its rows, PackBits 128, LZW 4096 per 9-bit code, Deflate 1032 each).
 * Refused bytes return INVALID_ARGUMENT with out->refusal saying why and the other fields
 * unspecified. A structure or value past the bytes is TRUNCATED; otherwise, when several hold,
 * compression (JPEG, then another) is said first, then a tag this reads that does not read
 * (MALFORMED), then form, then the layout. Otherwise LITRYN_OK, refusal ADMITTED. */
litryn_result litryn_tiff_header_read(const unsigned char *bytes, size_t count,
                                      litryn_tiff_header *out);

/* A row's shown samples, as litryn_tiff_decode hands it: `colours` then alpha if any, each pixel
 * in turn; 16-bit samples big-endian (PDF's order); grey dark at zero; alpha straight. */
size_t litryn_tiff_row_bytes(const litryn_tiff_header *header);

typedef litryn_result (*litryn_tiff_row_fn)(void *user, uint32_t y, const unsigned char *samples);

/* Decodes the image of a header litryn_tiff_header_read admitted, a row at a time, top first,
 * each borrowed for the call (litryn_tiff_row_bytes long): a band of strips or tiles is held,
 * never the whole picture (unless one strip is the whole picture). Associated alpha is divided
 * out, rounded (a colour over zero alpha is zero, and one past full is full).
 * Working memory stays within `memory_bytes`; *peak is the most held at once. Data that does not
 * decode returns INVALID_ARGUMENT with *why DAMAGED; past memory_bytes, LIMIT with *why LIMIT;
 * allocation failure OUT_OF_MEMORY; a row's failure stops the decode and is returned, *why
 * ADMITTED. */
litryn_result litryn_tiff_decode(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, const litryn_tiff_header *header,
                                 size_t memory_bytes, litryn_tiff_row_fn row, void *user,
                                 size_t *peak, litryn_tiff_refusal *why);

/* One decoded row as straight 8-bit RGBA, how a TIFF is shown where pixels are read (the preview,
 * effects): 16-bit samples rounded to v * 255 / 65535, grey copied to red, green and blue, CMYK
 * painted as a JPEG's is (each colour's light, 255 less its ink, times K's light over 255,
 * rounded), alpha 255 without one. */
void litryn_tiff_rgba(const litryn_tiff_header *header, const unsigned char *samples,
                      unsigned char *rgba);

#endif
