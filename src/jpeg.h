#ifndef LITRYN_JPEG_H
#define LITRYN_JPEG_H

#include "exif.h"
#include "icc.h"
#include "litryn/allocator.h"
#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* JPEG (ITU T.81) as an image's file: a closed profile, read without trust implication, file
 * access or metadata rotation. Admitted: baseline, extended sequential and progressive Huffman
 * coding at 8 bits, 1, 3 or 4 components, sampling factors 1 to 4 in integral ratios, restart
 * intervals, and APPn and comment segments, which are read for the JFIF density, EXIF's
 * orientation and resolution, XMP's resolution, an ICC profile and the Adobe transform alone. */

/* How the components' samples are read (litryn_jpeg_header.colour). */
typedef enum litryn_jpeg_colour
{
    LITRYN_JPEG_GREY,  /* One component. */
    LITRYN_JPEG_YCBCR, /* Three: JFIF, an Adobe transform other than 0, or otherwise. */
    LITRYN_JPEG_RGB,   /* Three, no JFIF: the Adobe transform 0, or components named R, G, B. */
    LITRYN_JPEG_CMYK,  /* Four: no Adobe marker, or its transform 0. */
    LITRYN_JPEG_YCCK   /* Four: an Adobe transform other than 0 (2 by its definition). */
} litryn_jpeg_colour;

/* Why bytes are refused (litryn_jpeg_header.refusal). */
typedef enum litryn_jpeg_refusal
{
    LITRYN_JPEG_ADMITTED,
    LITRYN_JPEG_MALFORMED, /* Not a JPEG this reads: structure, tables or entropy data. */
    LITRYN_JPEG_CODING,    /* Arithmetic, lossless, hierarchical, 12-bit, 2 components,
                            * fractional sampling, a height given later (DNL), or four
                            * components with no Adobe marker. */
    /* An embedded ICC profile (APP2 ICC_PROFILE) that PDF cannot carry for these samples
     * (litryn_icc_judge), or a part of one after the first scan, which readers never see. */
    LITRYN_JPEG_PROFILE,
    LITRYN_JPEG_LIMIT,    /* Past the decoder's memory bound (decoding only). */
    LITRYN_JPEG_TRUNCATED /* The bytes end before the image does (EOI): a copy cut short. */
} litryn_jpeg_refusal;

typedef struct litryn_jpeg_header
{
    uint32_t width, height;
    unsigned components; /* 1, 3 or 4. */
    litryn_jpeg_colour colour;
    bool progressive;
    /* An Adobe marker: four-component samples are stored inverted (its writers' convention). */
    bool adobe;
    /* JFIF density in dots per inch (unit 1) or per centimetre (unit 2), x then y; unit 0 or no
     * JFIF segment states no resolution. */
    unsigned density_unit;
    uint16_t density[2];
    /* The resolution the natural size reads: the JFIF density when it has a unit, else EXIF's
     * (the first Exif APP1), else XMP's (the first XMP APP1), else none (unit 0). */
    litryn_image_resolution resolution;
    /* EXIF's orientation, 1 to 8 (1 when none is stated): applied by output, not the decoder. */
    unsigned orientation;
    /* An embedded ICC profile's verdict for these samples: sRGB or another (LITRYN_ICC_REFUSED is
     * refused, PROFILE); `profile` false when there is none. */
    bool profile;
    litryn_icc_verdict verdict;
    /* Decoding only: the image's bytes, through its EOI; bytes after it are the file's. */
    size_t length;
    litryn_jpeg_refusal refusal;
} litryn_jpeg_header;

/* Whether bytes begin as a JPEG (SOI then a marker). */
bool litryn_jpeg_signature(const unsigned char *bytes, size_t count);

/* Reads the markers from SOI up to the first scan: the frame, density, orientation, profile and
 * transform, without allocation or entropy decoding (the decoder checks the rest). Bytes this
 * profile refuses return INVALID_ARGUMENT with out->refusal saying why (TRUNCATED when they end
 * inside a segment or before the first scan) and the other fields
 * unspecified; otherwise LITRYN_OK with out->refusal ADMITTED. */
litryn_result litryn_jpeg_header_read(const unsigned char *bytes, size_t count,
                                      litryn_jpeg_header *out);

/* The embedded ICC profile's parts of bytes the header admits, pointing into them, part k at
 * out->bytes[k - 1]: what PDF output writes as the profile's stream. INVALID_ARGUMENT when the
 * header refuses the bytes or they embed none. */
litryn_result litryn_jpeg_profile_parts(const unsigned char *bytes, size_t count,
                                        litryn_icc_parts *out);

/* Decodes the whole stream to straight RGBA (alpha 255) in top-left row order: width * height * 4
 * bytes allocated through `allocator` at _Alignof(max_align_t), the caller's to release so. Working
 * memory and the pixels together stay within `memory_bytes`; *peak is the most held at once.
 * Every segment, scan and entropy bit is checked: truncated or corrupt data, a missing scan, a
 * restart out of sequence, a wrong progression or bytes after EOI refuse; data that ends before
 * EOI, in a segment or the entropy data, refuses TRUNCATED, not MALFORMED. Refused bytes return
 * INVALID_ARGUMENT (LIMIT past memory_bytes) with header->refusal saying why and *rgba NULL;
 * allocation failure returns OUT_OF_MEMORY. Grey, RGB and YCbCr are as libjpeg-turbo's ISLOW
 * IDCT, fancy upsampling and colour conversion give them, exactly; CMYK and YCCK paint each
 * channel as light (255 less ink) times the light of K over 255, rounded. With `rgba` NULL the
 * stream is only checked, every segment, scan and entropy bit as above, with the same refusals:
 * no samples or pixels are made, so a sequential stream holds its tables and a progressive one
 * its coefficients, which its later scans refine. */
litryn_result litryn_jpeg_decode(litryn_allocator allocator, const unsigned char *bytes,
                                 size_t count, size_t memory_bytes, litryn_jpeg_header *header,
                                 unsigned char **rgba, size_t *peak);

#endif
