#include "png_header.h"

#include "exif.h"

#include <string.h>

static uint32_t be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

litryn_result litryn_png_header_read(const unsigned char *bytes, size_t count,
                                     litryn_png_header *out)
{
    static const unsigned char signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!out || (!bytes && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count < 8 || memcmp(bytes, signature, sizeof(signature)))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_png_header header = {0};
    bool first = true;
    size_t cursor = 8;
    /* A chunk is its length, type, payload and CRC: 12 bytes beside the payload. */
    while (count - cursor >= 12)
    {
        const uint32_t length = be32(bytes + cursor);
        const unsigned char *type = bytes + cursor + 4;
        const unsigned char *payload = bytes + cursor + 8;
        if (length > UINT32_C(0x7fffffff) || length > count - cursor - 12)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (first)
        {
            if (memcmp(type, "IHDR", 4) || length != 13)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            header.width = be32(payload);
            header.height = be32(payload + 4);
            if (!header.width || !header.height || header.width > UINT32_C(0x7fffffff) ||
                header.height > UINT32_C(0x7fffffff))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            /* Colour type 4 or 6 carries alpha. */
            header.transparent = payload[9] == 4 || payload[9] == 6;
            first = false;
        }
        else if (!memcmp(type, "tRNS", 4))
        {
            header.transparent = true;
        }
        else if (!memcmp(type, "pHYs", 4))
        {
            if (header.resolution || length != 9 || payload[8] > 1)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            header.resolution = true;
            header.metre = payload[8] == 1;
            header.per_unit[0] = be32(payload);
            header.per_unit[1] = be32(payload + 4);
            if (header.metre && (!header.per_unit[0] || !header.per_unit[1]))
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        else if (!memcmp(type, "IDAT", 4))
        {
            *out = header;
            return LITRYN_OK;
        }
        else if (!memcmp(type, "IHDR", 4) || !memcmp(type, "IEND", 4))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        cursor += (size_t)length + 12;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

static bool named(const unsigned char *type, const char *name)
{
    return !memcmp(type, name, 4);
}

static litryn_result refused(litryn_png_refusal *why, litryn_png_refusal reason)
{
    *why = reason;
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* Bit depths each colour type admits (PNG 11.2.2): grey 1, 2, 4, 8, 16; RGB 8, 16; palette 1, 2,
 * 4, 8; grey and alpha 8, 16; RGBA 8, 16. */
static bool depth_admitted(unsigned type, unsigned depth)
{
    switch (type)
    {
        case 0:
            return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
        case 3:
            return depth == 1 || depth == 2 || depth == 4 || depth == 8;
        case 2:
        case 4:
        case 6:
            return depth == 8 || depth == 16;
        default:
            return false;
    }
}

static litryn_result profile(const unsigned char *bytes, size_t count, litryn_png_refusal *why,
                             litryn_png_look *look)
{
    static const unsigned char signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (!why || (!bytes && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *why = LITRYN_PNG_ADMITTED;
    *look = (litryn_png_look){.orientation = 1};
    if (count < 8 || memcmp(bytes, signature, sizeof(signature)))
    {
        return refused(why, count && count < 8 && !memcmp(bytes, signature, count)
                                ? LITRYN_PNG_TRUNCATED
                                : LITRYN_PNG_MALFORMED);
    }
    bool header = false;
    bool data = false;
    bool data_ended = false; /* A chunk after the IDAT run: no IDAT may follow. */
    bool physical = false, exif = false, transparency = false, background = false;
    unsigned type_of = 0, depth = 0;
    unsigned palette = 0; /* PLTE's entries; zero before one. */
    size_t cursor = 8;
    while (cursor < count)
    {
        if (count - cursor < 12)
        {
            return refused(why, LITRYN_PNG_TRUNCATED);
        }
        const uint32_t length = be32(bytes + cursor);
        const unsigned char *type = bytes + cursor + 4;
        const unsigned char *payload = bytes + cursor + 8;
        if (length > UINT32_C(0x7fffffff))
        {
            return refused(why, LITRYN_PNG_MALFORMED);
        }
        if (length > count - cursor - 12)
        {
            return refused(why, LITRYN_PNG_TRUNCATED);
        }
        for (size_t i = 0; i < 4; ++i)
        {
            const unsigned char c = (unsigned char)(type[i] | 0x20);
            if (c < 'a' || c > 'z')
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
        }
        const bool critical = !(type[0] & 0x20);
        if (!header)
        {
            if (!named(type, "IHDR") || length != 13)
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            const uint32_t width = be32(payload);
            const uint32_t height = be32(payload + 4);
            type_of = payload[9];
            depth = payload[8];
            look->colour_type = type_of;
            look->depth = depth;
            look->interlaced = payload[12] == 1;
            if (!width || !height || width > UINT32_C(0x7fffffff) ||
                height > UINT32_C(0x7fffffff) || !depth_admitted(type_of, payload[8]) ||
                payload[10] != 0 || payload[11] != 0 || payload[12] > 1)
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            header = true;
        }
        else if (named(type, "IHDR"))
        {
            return refused(why, LITRYN_PNG_MALFORMED);
        }
        else if (named(type, "IDAT"))
        {
            /* A palette image's data needs its palette first (PNG 5.6). */
            if (data_ended || (type_of == 3 && !palette))
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            look->data = data ? look->data : cursor;
            data = true;
        }
        else if (named(type, "IEND"))
        {
            if (!data || length)
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            if (count - cursor != 12)
            {
                return refused(why, LITRYN_PNG_DAMAGED);
            }
            look->palette_entries = type_of == 3 ? palette : 0;
            look->keyed = transparency;
            look->direct = !look->interlaced && !transparency && type_of != 4 && type_of != 6;
            return LITRYN_OK;
        }
        else if (named(type, "PLTE"))
        {
            /* Once, before the data, tRNS and bKGD, in whole entries; none for grey. */
            if (palette || data || transparency || background || type_of == 0 || type_of == 4 ||
                !length || length > 768 || length % 3)
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            /* Entries past what the depth can index are cut, as libpng cuts them. */
            const unsigned most = type_of == 3 ? 1u << depth : 256u;
            palette = (unsigned)length / 3 < most ? (unsigned)length / 3 : most;
            look->palette = cursor + 8;
        }
        else
        {
            data_ended = data;
            if (named(type, "acTL") || named(type, "fcTL") || named(type, "fdAT"))
            {
                return refused(why, LITRYN_PNG_ANIMATION);
            }
            if (named(type, "cICP"))
            {
                return refused(why, LITRYN_PNG_HDR);
            }
            if (named(type, "tRNS"))
            {
                /* Once, before the data: a grey value, an RGB triple, or a palette's first
                 * entries' alpha after the palette; none with an alpha channel. */
                const bool shaped = type_of == 0   ? length == 2
                                    : type_of == 2 ? length == 6
                                    : type_of == 3 ? palette && length && length <= palette
                                                   : false;
                if (transparency || data || !shaped)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                transparency = true;
            }
            else if (named(type, "sRGB"))
            {
                /* Any rendering intent: the samples are sRGB and are not converted. */
                if (look->srgb || data || length != 1 || payload[0] > 3)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                look->srgb = true;
            }
            else if (named(type, "pHYs"))
            {
                /* As litryn_png_header_read takes it: what gives the natural size. */
                if (physical || data || length != 9 || payload[8] > 1 ||
                    (payload[8] == 1 && (!be32(payload) || !be32(payload + 4))))
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                physical = true;
            }
            else if (named(type, "eXIf"))
            {
                /* At most one, anywhere before IEND; its orientation is applied by output. */
                if (exif)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                exif = true;
                look->orientation = litryn_exif_orientation(payload, length);
            }
            else if (named(type, "gAMA"))
            {
                if (look->gamma_stated || data || length != 4)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                look->gamma_stated = true;
                look->gamma = be32(payload);
            }
            else if (named(type, "cHRM"))
            {
                if (look->chromaticities || data || length != 32)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                look->chromaticities = true;
                for (size_t k = 0; k < 8; ++k)
                {
                    look->chrm[k] = be32(payload + 4 * k);
                }
            }
            else if (named(type, "iCCP"))
            {
                /* A name of 1 to 79 bytes, its NUL, compression method 0, then the zlib stream. */
                size_t name = 0;
                while (name < length && name < 80 && payload[name])
                {
                    ++name;
                }
                if (look->profile_length || data || !name || name > 79 || length - name < 4 ||
                    payload[name + 1] != 0)
                {
                    return refused(why, LITRYN_PNG_MALFORMED);
                }
                look->profile = cursor + 8 + name + 2;
                look->profile_length = length - name - 2;
            }
            else if (critical)
            {
                return refused(why, LITRYN_PNG_MALFORMED);
            }
            else
            {
                /* Text, time, background, histogram, suggested palettes, significant bits,
                 * offsets, mastering metadata and any other ancillary chunk: they do not change
                 * how the picture looks, and are read for nothing. */
                background = background || named(type, "bKGD");
            }
        }
        cursor += (size_t)length + 12;
    }
    return refused(why, LITRYN_PNG_TRUNCATED);
}

litryn_result litryn_png_profile_read(const unsigned char *bytes, size_t count,
                                      litryn_png_refusal *why)
{
    litryn_png_look look;
    return profile(bytes, count, why, &look);
}

litryn_result litryn_png_look_read(const unsigned char *bytes, size_t count, litryn_png_look *out)
{
    litryn_png_refusal why;
    if (!out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_png_look look;
    const litryn_result r = profile(bytes, count, &why, &look);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *out = look;
    return LITRYN_OK;
}

litryn_result litryn_png_data_each(const unsigned char *bytes, size_t count,
                                   const litryn_png_look *look,
                                   litryn_result (*each)(void *, const unsigned char *, size_t),
                                   void *context)
{
    if (!bytes || !look || !each || look->data < 8 || look->data > count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t cursor = look->data;
    bool any = false;
    while (count - cursor >= 12 && named(bytes + cursor + 4, "IDAT"))
    {
        const uint32_t length = be32(bytes + cursor);
        if (length > count - cursor - 12)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const litryn_result r = each(context, bytes + cursor + 8, length);
        if (r != LITRYN_OK)
        {
            return r;
        }
        any = true;
        cursor += (size_t)length + 12;
    }
    return any ? LITRYN_OK : LITRYN_ERROR_INVALID_ARGUMENT;
}
