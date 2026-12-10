#ifndef LITRYN_IMAGE_COLOUR_H
#define LITRYN_IMAGE_COLOUR_H

#include "litryn/allocator.h"
#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* How a JPEG's or PNG's pixels are shown beside their samples (LIVE_PUBLISHING "Immutable image
 * paint"): their orientation and their colours, read the same by the graph, which refuses, and
 * the image owner, whose view PDF output writes from. The one place an image's colour space is
 * chosen: a PDF/X mode would write the sRGB case as an /ICCBased sRGB profile here. Decided by
 * what Chrome and Firefox show of the same file in the preview's SVG <image> (probed 1 Dec 2026):
 * each colour-manages an embedded ICC profile, takes an iCCP over an sRGB chunk, reads a gAMA
 * within 5% of 1/2.2 alone as sRGB, applies any other gAMA (with cHRM's primaries and white when
 * there is one, sRGB's otherwise) and ignores a cHRM without gAMA. */

typedef enum litryn_image_space
{
    /* The samples as stored, DeviceGray, DeviceRGB or DeviceCMYK: untagged, or stated as sRGB
     * (`srgb`: an sRGB chunk, a profile sRGB by colorimetry, a gAMA near 1/2.2 alone), or with a
     * cHRM and no gAMA. */
    LITRYN_IMAGE_DEVICE,
    /* An embedded ICC profile: /ICCBased with its bytes, N its samples' components. */
    LITRYN_IMAGE_ICC,
    /* A PNG's gAMA, with its cHRM if any: /CalGray (one component) or /CalRGB. */
    LITRYN_IMAGE_CALIBRATED
} litryn_image_space;

typedef enum litryn_image_colour_refusal
{
    LITRYN_IMAGE_COLOUR_ADMITTED,
    /* An ICC profile PDF cannot carry for these samples (litryn_icc_judge), or a PNG's iCCP that
     * does not inflate to the profile its header states. */
    LITRYN_IMAGE_COLOUR_PROFILE,
    /* A PNG's gAMA of zero, or a cHRM beside it whose chromaticities make no colours (a y of zero,
     * primaries on one line). */
    LITRYN_IMAGE_COLOUR_COLORIMETRY
} litryn_image_colour_refusal;

typedef struct litryn_image_colour
{
    /* EXIF's orientation (a JPEG's APP1, a PNG's eXIf, a TIFF's IFD0), 1 to 8: applied by output as
     * an exact matrix; 5 to 8 swap the natural size's axes. */
    unsigned orientation;
    litryn_image_space space;
    /* The samples' components as PDF writes them: a JPEG's or TIFF's 1, 3 or 4; a PNG's 3, or 1 for
     * grey (colour types 0 and 4) in ICC or CALIBRATED, written as one channel then. */
    unsigned components;
    bool srgb; /* DEVICE stated as sRGB. */
    /* ICC: the profile's size, and its bytes: a JPEG's APP2 parts (litryn_jpeg_profile_parts);
     * `deflated`, a PNG's iCCP zlib stream at [offset, offset + length) of the file, which PDF
     * writes as it is with /FlateDecode; or a TIFF's tag 34675 at [offset, offset + length),
     * the profile's own size. */
    uint32_t profile_bytes;
    uint32_t profile_version; /* ICC: its header's version (icc.h's litryn_icc_version). */
    bool deflated;
    size_t offset, length;
    /* CALIBRATED: the decoding exponent (100000 over gAMA), the white point in XYZ (Y 1), and the
     * linear RGB to XYZ matrix, red's column first (PDF's /Matrix order). */
    double gamma;
    double white[3];
    double matrix[9];
} litryn_image_colour;

/* The colour statement of a JPEG, PNG or TIFF whose header or profile admits it: INVALID_ARGUMENT
 * with *why for the refusals above (or LITRYN_IMAGE_COLOUR_ADMITTED for bytes that are neither or
 * that their own reader refuses), OUT_OF_MEMORY when inflating an iCCP fails to allocate. An iCCP
 * stating more than deflate could make of its bytes (1032 each) refuses without allocating. */
litryn_result litryn_image_colour_read(litryn_allocator allocator, const unsigned char *bytes,
                                       size_t count, litryn_image_colour *out,
                                       litryn_image_colour_refusal *why);

#endif
