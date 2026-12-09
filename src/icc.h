#ifndef LITRYN_ICC_H
#define LITRYN_ICC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* An ICC profile embedded in an image file, judged without allocation or colour conversion: a
 * JPEG carries it in APP2 parts, a PNG whole (inflated from its iCCP). */

/* The profile's bytes as parts: part k of `count` at bytes[k - 1], `lengths[k - 1]` long; `seen`
 * parts were found, `total` bytes in all. A PNG's profile is one part. */
typedef struct litryn_icc_parts
{
    const unsigned char *bytes[255];
    size_t lengths[255];
    unsigned count, seen;
    size_t total;
} litryn_icc_parts;

/* The data colour space a profile must have for an image's samples (ICC.1 7.2.6). */
typedef enum litryn_icc_space
{
    LITRYN_ICC_GRAY = 0x47524159, /* 'GRAY' */
    LITRYN_ICC_RGB = 0x52474220,  /* 'RGB ' */
    LITRYN_ICC_CMYK = 0x434D594B  /* 'CMYK' */
} litryn_icc_space;

typedef enum litryn_icc_verdict
{
    /* Not one PDF can carry for these samples: its parts incomplete, its header or tag table
     * past its bytes, no `acsp`, a version other than 2 or 4, a class other than input, display,
     * output or colour space (a device link, abstract or named-colour profile), a connection
     * space other than XYZ or Lab, or a data colour space other than `space`. */
    LITRYN_ICC_REFUSED,
    /* sRGB by its colorimetry (an RGB display profile whose colorants and curves are IEC
     * 61966-2-1's, never judged by name), which is DeviceRGB as untagged samples are. */
    LITRYN_ICC_SRGB,
    /* Any other: written as /ICCBased with its bytes. */
    LITRYN_ICC_PROFILE
} litryn_icc_verdict;

/* The verdict on the parts for samples in `space`, and the profile's size (its header's) in
 * *size; reads only within the parts. */
litryn_icc_verdict litryn_icc_judge(const litryn_icc_parts *parts, litryn_icc_space space,
                                    uint32_t *size);

/* The version in the parts' header (bytes 8 to 11: the major version, the minor and bug-fix in a
 * byte's nibbles, two zero bytes), zero when the parts do not reach it. */
uint32_t litryn_icc_version(const litryn_icc_parts *parts);

/* Whether PDF/X-4 output writes a profile of this version: major 2, or major 4 with minor 0 to 4.
 * ISO 15930-7 is read as citing ICC.1:2004-10 (4.2); 4.3 (ICC.1:2010) and 4.4 (ICC.1:2022) are
 * written with a warning, as the maintainer decided (LIVE_PUBLISHING "PDF/X-4"); later versions
 * (5, iccMAX) are refused. */
bool litryn_icc_version_pdfx(uint32_t version);
/* Whether such a profile is newer than the 4.2 PDF/X-4 is read as citing: 4.3 or 4.4. */
bool litryn_icc_version_pdfx_newer(uint32_t version);

#endif
