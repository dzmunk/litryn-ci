#include "image_colour.h"

#include "icc.h"
#include "jpeg.h"
#include "pdf.h"
#include "png_header.h"
#include "tiff.h"

#include <string.h>

static litryn_result refuse(litryn_image_colour_refusal *why, litryn_image_colour_refusal reason)
{
    *why = reason;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* The white point and RGB-to-XYZ matrix that chromaticities give (x then y, times 100000: white,
 * red, green, blue), white's Y 1; false when they make no colours. */
static bool calibrate(const uint32_t chrm[8], double white[3], double matrix[9])
{
    double x[4], y[4];
    for (size_t k = 0; k < 4; ++k)
    {
        if (!chrm[2 * k + 1])
        {
            return false;
        }
        x[k] = (double)chrm[2 * k] / 100000.0;
        y[k] = (double)chrm[2 * k + 1] / 100000.0;
    }
    /* The primaries' XYZ at Y 1, columns red, green, blue. */
    double m[3][3];
    for (size_t c = 0; c < 3; ++c)
    {
        m[0][c] = x[c + 1] / y[c + 1];
        m[1][c] = 1.0;
        m[2][c] = (1.0 - x[c + 1] - y[c + 1]) / y[c + 1];
    }
    const double w[3] = {x[0] / y[0], 1.0, (1.0 - x[0] - y[0]) / y[0]};
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(det > 1e-9 || det < -1e-9))
    {
        return false;
    }
    /* Each primary's scale, so the three at full sum to white (Cramer's rule). */
    double s[3];
    for (size_t c = 0; c < 3; ++c)
    {
        double t[3][3];
        memcpy(t, m, sizeof(t));
        for (size_t r = 0; r < 3; ++r)
        {
            t[r][c] = w[r];
        }
        s[c] = (t[0][0] * (t[1][1] * t[2][2] - t[1][2] * t[2][1]) -
                t[0][1] * (t[1][0] * t[2][2] - t[1][2] * t[2][0]) +
                t[0][2] * (t[1][0] * t[2][1] - t[1][1] * t[2][0])) /
               det;
        if (!(s[c] > 0))
        {
            return false;
        }
    }
    memcpy(white, w, sizeof(w));
    for (size_t c = 0; c < 3; ++c)
    {
        for (size_t r = 0; r < 3; ++r)
        {
            matrix[c * 3 + r] = m[r][c] * s[c];
        }
    }
    return true;
}

/* A PNG's iCCP inflated and judged: its size, and whether it is sRGB. The output grows from four
 * times the stream to what deflate can make of it (1032 per byte). */
static litryn_result png_profile(litryn_allocator allocator, const unsigned char *stream,
                                 size_t length, litryn_icc_space space, litryn_icc_verdict *verdict,
                                 uint32_t *size, uint32_t *version)
{
    if (length > SIZE_MAX / 1032)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t most = length * 1032;
    size_t capacity = length < most / 4 ? length * 4 : most;
    capacity = capacity < 132 ? (most < 132 ? most : 132) : capacity;
    for (;;)
    {
        void *buffer = NULL;
        litryn_result r = litryn_allocate(allocator, capacity ? capacity : 1, 1, &buffer);
        if (r != LITRYN_OK)
        {
            return r;
        }
        size_t written = 0;
        r = litryn_pdf_inflate(stream, length, buffer, capacity, &written);
        if (r == LITRYN_OK)
        {
            const litryn_icc_parts parts = {
                .bytes = {buffer}, .lengths = {written}, .count = 1, .seen = 1, .total = written};
            *verdict = litryn_icc_judge(&parts, space, size);
            *version = litryn_icc_version(&parts);
            /* The profile is the whole stream: its header's size is what inflates. */
            if (*size != written)
            {
                *verdict = LITRYN_ICC_REFUSED;
            }
        }
        litryn_deallocate(allocator, buffer, capacity ? capacity : 1, 1);
        if (r == LITRYN_OK)
        {
            return LITRYN_OK;
        }
        if (r != LITRYN_ERROR_LIMIT || capacity == most)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        capacity = capacity <= most / 2 ? capacity * 2 : most;
    }
}

static litryn_result png_colour(litryn_allocator allocator, const unsigned char *bytes,
                                size_t count, litryn_image_colour *out,
                                litryn_image_colour_refusal *why)
{
    litryn_png_look look;
    if (litryn_png_look_read(bytes, count, &look) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const bool grey = look.colour_type == 0 || look.colour_type == 4;
    litryn_image_colour c = {
        .orientation = look.orientation, .space = LITRYN_IMAGE_DEVICE, .components = 3};
    if (look.profile_length)
    {
        /* An iCCP, which overrides an sRGB chunk and gAMA and cHRM, as both browsers read it. */
        litryn_icc_verdict verdict = LITRYN_ICC_REFUSED;
        uint32_t size = 0, version = 0;
        const litryn_result r =
            png_profile(allocator, bytes + look.profile, look.profile_length,
                        grey ? LITRYN_ICC_GRAY : LITRYN_ICC_RGB, &verdict, &size, &version);
        if (r == LITRYN_ERROR_OUT_OF_MEMORY)
        {
            return r;
        }
        if (r != LITRYN_OK || verdict == LITRYN_ICC_REFUSED)
        {
            return refuse(why, LITRYN_IMAGE_COLOUR_PROFILE);
        }
        if (verdict == LITRYN_ICC_SRGB)
        {
            c.srgb = true;
        }
        else
        {
            c.space = LITRYN_IMAGE_ICC;
            c.components = grey ? 1 : 3;
            c.profile_bytes = size;
            c.profile_version = version;
            c.deflated = true;
            c.offset = look.profile;
            c.length = look.profile_length;
        }
    }
    else if (look.srgb)
    {
        c.srgb = true;
    }
    else if (look.gamma_stated)
    {
        if (!look.gamma)
        {
            return refuse(why, LITRYN_IMAGE_COLOUR_COLORIMETRY);
        }
        /* Within 5% of 1/2.2 alone (22 times gAMA from 950000 to 1050000, libpng's threshold,
         * which both browsers apply) is sRGB. */
        const uint64_t g22 = (uint64_t)look.gamma * 22u;
        if (!look.chromaticities && g22 >= 950000u && g22 <= 1050000u)
        {
            c.srgb = true;
        }
        else
        {
            /* sRGB's primaries and D65 white where no cHRM states others. */
            static const uint32_t srgb_chrm[8] = {31270, 32900, 64000, 33000,
                                                  30000, 60000, 15000, 6000};
            if (!calibrate(look.chromaticities ? look.chrm : srgb_chrm, c.white, c.matrix))
            {
                return refuse(why, LITRYN_IMAGE_COLOUR_COLORIMETRY);
            }
            c.space = LITRYN_IMAGE_CALIBRATED;
            c.components = grey ? 1 : 3;
            c.gamma = 100000.0 / (double)look.gamma;
        }
    }
    *out = c;
    return LITRYN_OK;
}

litryn_result litryn_image_colour_read(litryn_allocator allocator, const unsigned char *bytes,
                                       size_t count, litryn_image_colour *out,
                                       litryn_image_colour_refusal *why)
{
    if (!out || !why || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *why = LITRYN_IMAGE_COLOUR_ADMITTED;
    if (litryn_jpeg_signature(bytes, count))
    {
        litryn_jpeg_header h;
        if (litryn_jpeg_header_read(bytes, count, &h) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_image_colour c = {.orientation = h.orientation,
                                 .space = LITRYN_IMAGE_DEVICE,
                                 .components = h.components,
                                 .srgb = h.profile && h.verdict == LITRYN_ICC_SRGB};
        if (h.profile && h.verdict == LITRYN_ICC_PROFILE)
        {
            litryn_icc_parts parts;
            uint32_t size = 0;
            if (litryn_jpeg_profile_parts(bytes, count, &parts) != LITRYN_OK ||
                litryn_icc_judge(&parts,
                                 h.components == 1   ? LITRYN_ICC_GRAY
                                 : h.components == 3 ? LITRYN_ICC_RGB
                                                     : LITRYN_ICC_CMYK,
                                 &size) != LITRYN_ICC_PROFILE)
            {
                return refuse(why, LITRYN_IMAGE_COLOUR_PROFILE);
            }
            c.space = LITRYN_IMAGE_ICC;
            c.profile_bytes = size;
            c.profile_version = litryn_icc_version(&parts);
        }
        *out = c;
        return LITRYN_OK;
    }
    if (litryn_tiff_signature(bytes, count))
    {
        /* A TIFF's IFD0: EXIF's orientation, and its ICC profile (tag 34675) whole, which PDF
         * writes as it is. */
        litryn_tiff_header h;
        if (litryn_tiff_header_read(bytes, count, &h) != LITRYN_OK)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        litryn_image_colour c = {
            .orientation = h.orientation, .space = LITRYN_IMAGE_DEVICE, .components = h.colours};
        if (h.profile_length)
        {
            litryn_icc_parts parts = {.count = 1, .seen = 1, .total = h.profile_length};
            parts.bytes[0] = bytes + h.profile;
            parts.lengths[0] = h.profile_length;
            uint32_t size = 0;
            const litryn_icc_verdict verdict = litryn_icc_judge(&parts,
                                                                h.colours == 1   ? LITRYN_ICC_GRAY
                                                                : h.colours == 3 ? LITRYN_ICC_RGB
                                                                                 : LITRYN_ICC_CMYK,
                                                                &size);
            if (verdict == LITRYN_ICC_REFUSED)
            {
                return refuse(why, LITRYN_IMAGE_COLOUR_PROFILE);
            }
            c.srgb = verdict == LITRYN_ICC_SRGB;
            if (verdict == LITRYN_ICC_PROFILE)
            {
                c.space = LITRYN_IMAGE_ICC;
                c.profile_bytes = size;
                c.profile_version = litryn_icc_version(&parts);
                c.offset = h.profile;
                c.length = size;
            }
        }
        *out = c;
        return LITRYN_OK;
    }
    return png_colour(allocator, bytes, count, out, why);
}
