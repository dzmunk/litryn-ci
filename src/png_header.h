#ifndef LITRYN_PNG_HEADER_H
#define LITRYN_PNG_HEADER_H

#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What a PNG's header says about its size, read without decoding: IHDR's pixel width and height
 * and, when a pHYs chunk precedes the image data, its pixels per unit on each axis and whether
 * that unit is the metre, and whether its samples can be transparent. No allocation, decompression,
 * CRC or trust implication: the decoder, where there is one, checks the rest. */
typedef struct litryn_png_header
{
    uint32_t width, height;
    bool resolution;      /* A pHYs chunk was read. */
    bool metre;           /* Its unit is the metre (1); otherwise it states only an aspect. */
    uint32_t per_unit[2]; /* Its pixels per unit, x then y. */
    /* Its samples can be transparent: an alpha channel (colour type 4 or 6) or a tRNS chunk
     * before the image data. */
    bool transparent;
} litryn_png_header;

/* Reads the signature, IHDR first (13 bytes, both sides 1 to 2^31 - 1), then chunk headers up to
 * the first IDAT, each bounded by the bytes given; at most one pHYs (9 bytes) before it. Bytes
 * that end before IDAT, a wrong signature or a malformed chunk return INVALID_ARGUMENT with *out
 * unchanged. A pHYs in metres with zero pixels per unit on either axis is malformed. */
litryn_result litryn_png_header_read(const unsigned char *bytes, size_t count,
                                     litryn_png_header *out);

/* Why the image route does not read a PNG (litryn_png_profile_read). */
typedef enum litryn_png_refusal
{
    LITRYN_PNG_ADMITTED,
    LITRYN_PNG_MALFORMED, /* Its signature, IHDR or a chunk's structure or order does not read. */
    LITRYN_PNG_TRUNCATED, /* Its bytes end before IEND does: a copy or download cut short. */
    LITRYN_PNG_DAMAGED,   /* A chunk's CRC, its compressed data, or bytes after IEND. */
    LITRYN_PNG_ANIMATION, /* An animated PNG (APNG: acTL, fcTL, fdAT). */
    LITRYN_PNG_HDR        /* A coding-independent code point chunk (cICP): HDR or wide colour. */
} litryn_png_refusal;

/* The image route's profile, read from chunk headers alone without allocation, decompression or
 * CRC (the decoder checks those, DAMAGED): the signature, IHDR first, then every chunk to IEND,
 * which ends the bytes. Admitted: every colour type at each bit depth PNG gives it, interlaced
 * or not; a PLTE (required before a palette image's data, none for grey) and a tRNS shaped for
 * the colour type, each once, before the data; an sRGB of any intent, a gAMA (4 bytes), a cHRM
 * (32 bytes), an iCCP (a name of 1 to 79 bytes, compression method 0) and a pHYs as
 * litryn_png_header_read takes it, each once before the data; at most one eXIf; and every other
 * ancillary chunk, read for nothing. What the colour chunks and eXIf say is litryn_png_look_read's.
 * Refused: an animation chunk ANIMATION, cICP HDR; an unknown critical chunk, a chunk out of its
 * place or shape and other depths MALFORMED; bytes ending first TRUNCATED, bytes after IEND
 * DAMAGED. Returns LITRYN_OK with *why ADMITTED, or INVALID_ARGUMENT with *why set. */
litryn_result litryn_png_profile_read(const unsigned char *bytes, size_t count,
                                      litryn_png_refusal *why);

/* What an admitted PNG says about how it looks, beside its pixels: read with the profile, so
 * bytes it refuses are INVALID_ARGUMENT here too. */
typedef struct litryn_png_look
{
    unsigned colour_type, depth;
    bool interlaced;
    unsigned orientation; /* eXIf's (litryn_exif_orientation), 1 without one. */
    bool srgb;            /* An sRGB chunk. */
    bool gamma_stated;    /* A gAMA chunk, */
    uint32_t gamma;       /* its value, the encoding exponent times 100000. */
    /* cHRM's white point, then red, green and blue, each x then y, times 100000. */
    bool chromaticities;
    uint32_t chrm[8];
    /* An iCCP's compressed profile (a zlib stream) at [profile, profile + profile_length) of the
     * bytes; profile_length 0 without one. */
    size_t profile, profile_length;
    /* A palette image's PLTE entries (three bytes each) from `palette`, as many as its depth
     * indexes (longer ones cut, as libpng cuts them); zero entries for the other types. */
    size_t palette;
    unsigned palette_entries;
    bool keyed; /* A tRNS chunk: some samples are transparent. */
    /* The first IDAT chunk's offset (its length field); the run of IDAT chunks from it holds the
     * image's zlib stream, filtered rows by PNG's predictors. */
    size_t data;
    /* Those rows can be shown as they are stored, the zlib stream copied (a PDF's FlateDecode
     * with PNG predictors, a palette indexed): not interlaced, no alpha channel and no tRNS. */
    bool direct;
} litryn_png_look;

/* Calls `each` with every IDAT chunk's payload of an admitted PNG's look, in order: their
 * concatenation is the image's zlib stream. Stops at the first result that is not LITRYN_OK and
 * returns it; INVALID_ARGUMENT for bytes the look does not describe. */
litryn_result litryn_png_data_each(const unsigned char *bytes, size_t count,
                                   const litryn_png_look *look,
                                   litryn_result (*each)(void *, const unsigned char *, size_t),
                                   void *context);

litryn_result litryn_png_look_read(const unsigned char *bytes, size_t count, litryn_png_look *out);

/* The CRC-32 (ISO 3309) a chunk's type and data close with, for the PNGs core and the raster
 * provider write: `crc` continued over the bytes, 0 to begin. */
uint32_t litryn_png_crc(uint32_t crc, const unsigned char *bytes, size_t count);

/* PNG's five row filters (PNG 9.2) on `row`, `length` bytes, against the row above (zeros for the
 * first), `bpp` bytes a pixel: the one whose bytes, read as signed, sum smallest in magnitude
 * (PNG's own heuristic; the lowest type on a tie), written to out[0, length + 1) after its type
 * byte. `trial` holds length + 1 bytes of scratch. Every PNG and predicted PDF plane core and the
 * raster provider write filters its rows here. */
void litryn_png_filter_row(const unsigned char *row, const unsigned char *above, size_t length,
                           size_t bpp, unsigned char *trial, unsigned char *out);

#endif
