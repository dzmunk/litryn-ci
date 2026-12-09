#ifndef LITRYN_TEST_PDF_SAMPLES_H
#define LITRYN_TEST_PDF_SAMPLES_H
/* An image XObject as PDF output writes it, read back independently of the writer: its stream
 * found by its /Length object, inflated by core's inflater (pdf.h, held to zlib by its own
 * differential test) when it is /FlateDecode (an expanded PDF's, pdf_streams.h, is not), and its
 * PNG predictors (/Predictor 15), when it has them, undone by PNG's rules, then shown as straight
 * 8-bit RGBA by PDF's rules for its space: DeviceGray, DeviceRGB, one or three components of an ICC
 * or calibrated space, or /Indexed over RGB; 16 bits rounded to 8 as v * 255 / 65535, lower depths
 * scaled. Its /SMask, when it names one, gives the alpha; as each fills the unit square (PDF
 * 32000-1 11.6.5.3), an image of other dimensions than its mask is shown on the mask's grid, each
 * pixel the image's sample whose square holds the pixel's centre. */
#include "pdf.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char *pdf_samples_find(const unsigned char *from, const unsigned char *end,
                                             const char *needle)
{
    const size_t n = strlen(needle);
    for (const unsigned char *p = from; p && p + n <= end; ++p)
    {
        if (!memcmp(p, needle, n))
        {
            return p;
        }
    }
    return NULL;
}

/* Object `id`'s body, after "id 0 obj\n". */
static const unsigned char *pdf_samples_object(const unsigned char *pdf, size_t length,
                                               unsigned long id)
{
    char head[40];
    const int n = snprintf(head, sizeof(head), "\n%lu 0 obj\n", id);
    const unsigned char *at = pdf_samples_find(pdf, pdf + length, head);
    return at ? at + n : NULL;
}

static unsigned long pdf_samples_number(const unsigned char *at, const unsigned char *end,
                                        const char *key, unsigned long otherwise)
{
    const unsigned char *k = pdf_samples_find(at, end, key);
    return k ? strtoul((const char *)k + strlen(key), NULL, 10) : otherwise;
}

/* The components of a pixel: its /DecodeParms' /Colors, else its colour space's (an
 * /ICCBased profile's /N). */
static unsigned long pdf_samples_colours(const unsigned char *pdf, size_t length,
                                         const unsigned char *dictionary, const unsigned char *open)
{
    const unsigned char *icc = pdf_samples_find(dictionary, open, "/ColorSpace [/ICCBased ");
    const unsigned char *profile =
        icc ? pdf_samples_object(pdf, length, strtoul((const char *)icc + 23, NULL, 10)) : NULL;
    return pdf_samples_find(dictionary, open, "/Colors ")
               ? pdf_samples_number(dictionary, open, "/Colors ", 1)
           : profile ? pdf_samples_number(profile, profile + 40, "/N ", 0)
           : pdf_samples_find(dictionary, open, "/ColorSpace /DeviceRGB") ||
                   pdf_samples_find(dictionary, open, "/ColorSpace [/CalRGB")
               ? 3
               : 1;
}

/* The stream of the dictionary at `dictionary`, inflated and unpredicted into *rows (malloc'd,
 * height rows of *row_bytes each); its dictionary ends at *dictionary_end. */
static bool pdf_samples_rows(const unsigned char *pdf, size_t length,
                             const unsigned char *dictionary, unsigned char **rows,
                             size_t *row_bytes, const unsigned char **dictionary_end)
{
    const unsigned char *end = pdf + length;
    const unsigned char *open = pdf_samples_find(dictionary, end, ">>\nstream\n");
    if (!open)
    {
        return false;
    }
    *dictionary_end = open;
    const unsigned char *key = NULL;
    for (const unsigned char *p = dictionary; p < open; ++p)
    {
        key = !memcmp(p, "/Length ", 8) ? p : key;
    }
    const unsigned char *body =
        key ? pdf_samples_object(pdf, length, strtoul((const char *)key + 8, NULL, 10)) : NULL;
    const bool predictor = pdf_samples_find(dictionary, open, "/Predictor 15 ") != NULL;
    const bool flate = pdf_samples_find(dictionary, open, "/Filter /FlateDecode") != NULL;
    if (!body || (predictor && !flate))
    {
        return false;
    }
    const size_t stream_length = strtoul((const char *)body, NULL, 10);
    const unsigned char *stream = open + 10;
    if (stream_length > (size_t)(end - stream) || memcmp(stream + stream_length, "\nendstream", 10))
    {
        return false;
    }
    const unsigned long width = pdf_samples_number(dictionary, open, "/Width ", 0);
    const unsigned long height = pdf_samples_number(dictionary, open, "/Height ", 0);
    const unsigned long colours = pdf_samples_colours(pdf, length, dictionary, open);
    const unsigned long depth = pdf_samples_number(dictionary, open, "/BitsPerComponent ", 8);
    if ((predictor && pdf_samples_number(dictionary, open, "/Columns ", 0) != width) || !width ||
        !height)
    {
        return false;
    }
    const size_t bits = (size_t)width * colours * depth;
    *row_bytes = (bits + 7) / 8;
    const size_t bpp = colours * depth >= 8 ? colours * depth / 8 : 1;
    const size_t filtered = (*row_bytes + predictor) * height;
    unsigned char *raw = malloc(filtered + 1);
    size_t written = 0;
    if (raw && !flate && stream_length <= filtered)
    {
        memcpy(raw, stream, stream_length); /* Expanded (pdf_streams.h): its samples as they are. */
        written = stream_length;
    }
    if (!raw ||
        (flate &&
         litryn_pdf_inflate(stream, stream_length, raw, filtered + 1, &written) != LITRYN_OK) ||
        written != filtered)
    {
        free(raw);
        return false;
    }
    unsigned char *out = calloc(height, *row_bytes);
    if (!out)
    {
        free(raw);
        return false;
    }
    for (size_t y = 0; y < height; ++y)
    {
        /* Unpredicted rows are the samples as they are (type 0). */
        const unsigned char type = predictor ? raw[y * (*row_bytes + 1)] : 0;
        const unsigned char *in = raw + y * (*row_bytes + predictor) + predictor;
        unsigned char *row = out + y * *row_bytes;
        const unsigned char *above = y ? row - *row_bytes : NULL;
        if (type > 4)
        {
            free(raw);
            free(out);
            return false;
        }
        for (size_t i = 0; i < *row_bytes; ++i)
        {
            const int a = i >= bpp ? row[i - bpp] : 0;
            const int b = above ? above[i] : 0;
            const int c = above && i >= bpp ? above[i - bpp] : 0;
            const int p = a + b - c;
            const int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
            const int paeth = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            const int predicted = type == 0   ? 0
                                  : type == 1 ? a
                                  : type == 2 ? b
                                  : type == 3 ? (a + b) / 2
                                              : paeth;
            row[i] = (unsigned char)(in[i] + predicted);
        }
    }
    free(raw);
    *rows = out;
    return true;
}

static unsigned pdf_samples_at(const unsigned char *row, size_t index, unsigned depth)
{
    if (depth == 16)
    {
        const unsigned v = (unsigned)row[index * 2] << 8 | row[index * 2 + 1];
        return (v * 255u + 32767u) / 65535u;
    }
    if (depth == 8)
    {
        return row[index];
    }
    const size_t bit = index * depth;
    const unsigned v = (row[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
    return v;
}

/* The image whose dictionary starts at `dictionary` as RGBA (malloc'd, width * height * 4). */
static bool pdf_samples_rgba(const unsigned char *pdf, size_t length,
                             const unsigned char *dictionary, unsigned char **rgba,
                             uint32_t *width_out, uint32_t *height_out)
{
    unsigned char *rows = NULL;
    size_t row_bytes = 0;
    const unsigned char *open = NULL;
    if (!pdf_samples_rows(pdf, length, dictionary, &rows, &row_bytes, &open))
    {
        return false;
    }
    unsigned long width = pdf_samples_number(dictionary, open, "/Width ", 0);
    unsigned long height = pdf_samples_number(dictionary, open, "/Height ", 0);
    const unsigned depth = (unsigned)pdf_samples_number(dictionary, open, "/BitsPerComponent ", 8);
    const unsigned colours = (unsigned)pdf_samples_colours(pdf, length, dictionary, open);
    const unsigned char *indexed = pdf_samples_find(dictionary, open, "[/Indexed ");
    const unsigned char *palette = indexed ? pdf_samples_find(indexed, open, " <") : NULL;
    unsigned char *out = malloc((size_t)width * height * 4);
    bool ok = out && (!indexed || palette);
    for (size_t y = 0; ok && y < height; ++y)
    {
        const unsigned char *row = rows + y * row_bytes;
        for (size_t x = 0; x < width; ++x)
        {
            unsigned char *pixel = out + (y * width + x) * 4;
            pixel[3] = 255;
            if (indexed)
            {
                const unsigned index = pdf_samples_at(row, x, depth);
                for (size_t k = 0; k < 3; ++k)
                {
                    char pair[3] = {(char)palette[2 + (index * 3 + k) * 2],
                                    (char)palette[3 + (index * 3 + k) * 2], 0};
                    pixel[k] = (unsigned char)strtoul(pair, NULL, 16);
                }
            }
            else if (colours == 1)
            {
                const unsigned v = pdf_samples_at(row, x, depth);
                const unsigned scaled = depth < 8 ? v * 255u / ((1u << depth) - 1) : v;
                pixel[0] = pixel[1] = pixel[2] = (unsigned char)scaled;
            }
            else
            {
                for (size_t k = 0; k < 3; ++k)
                {
                    pixel[k] = (unsigned char)pdf_samples_at(row, x * 3 + k, depth);
                }
            }
        }
    }
    free(rows);
    const unsigned char *mask = ok ? pdf_samples_find(dictionary, open, "/SMask ") : NULL;
    if (mask)
    {
        const unsigned char *body =
            pdf_samples_object(pdf, length, strtoul((const char *)mask + 7, NULL, 10));
        unsigned char *alpha = NULL;
        uint32_t w = 0, h = 0;
        ok = body && pdf_samples_find(body, body + 160, "/ColorSpace /DeviceGray") &&
             pdf_samples_rgba(pdf, length, body, &alpha, &w, &h);
        unsigned char *shown = ok && (w != width || h != height) ? malloc((size_t)w * h * 4) : out;
        ok = ok && shown;
        for (size_t y = 0; ok && shown != out && y < h; ++y)
        {
            for (size_t x = 0; x < w; ++x)
            {
                const size_t from =
                    ((2 * y + 1) * height / (2 * h)) * width + (2 * x + 1) * width / (2 * w);
                memcpy(shown + (y * w + x) * 4, out + from * 4, 4);
            }
        }
        if (shown != out)
        {
            free(out);
            out = shown;
        }
        for (size_t i = 0; ok && i < (size_t)w * h; ++i)
        {
            out[i * 4 + 3] = alpha[i * 4];
        }
        free(alpha);
        width = w;
        height = h;
    }
    if (!ok)
    {
        free(out);
        return false;
    }
    *rgba = out;
    *width_out = (uint32_t)width;
    *height_out = (uint32_t)height;
    return true;
}
#endif
