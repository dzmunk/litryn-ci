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

uint32_t litryn_png_crc(uint32_t crc, const unsigned char *bytes, size_t count)
{
    /* The reflected polynomial 0xedb88320, a byte at a time. */
    static const uint32_t table[256] = {
        0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u,
        0x9e6495a3u, 0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu,
        0xe7b82d07u, 0x90bf1d91u, 0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu, 0x1adad47du,
        0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u, 0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu,
        0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u, 0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u,
        0xa2677172u, 0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu, 0x35b5a8fau, 0x42b2986cu,
        0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u, 0x26d930acu,
        0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
        0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu,
        0xb6662d3du, 0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu,
        0x9fbfe4a5u, 0xe8b8d433u, 0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu,
        0x086d3d2du, 0x91646c97u, 0xe6635c01u, 0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu,
        0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u, 0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau,
        0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u, 0x4db26158u, 0x3ab551ceu,
        0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu, 0x4369e96au,
        0x346ed9fcu, 0xad678846u, 0xda60b8d0u, 0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
        0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u,
        0xce61e49fu, 0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u,
        0xb7bd5c3bu, 0xc0ba6cadu, 0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u,
        0x9dd277afu, 0x04db2615u, 0x73dc1683u, 0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u,
        0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u, 0xf00f9344u, 0x8708a3d2u, 0x1e01f268u,
        0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u, 0xfed41b76u, 0x89d32be0u,
        0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u, 0xd6d6a3e8u,
        0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
        0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu,
        0x4669be79u, 0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u, 0xcc0c7795u, 0xbb0b4703u,
        0x220216b9u, 0x5505262fu, 0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u,
        0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du, 0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au,
        0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u, 0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu,
        0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u, 0x86d3d2d4u, 0xf1d4e242u,
        0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u, 0x88085ae6u,
        0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
        0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du,
        0x3e6e77dbu, 0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u,
        0x47b2cf7fu, 0x30b5ffe9u, 0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u,
        0xcdd70693u, 0x54de5729u, 0x23d967bfu, 0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
        0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
    };
    crc = ~crc;
    for (size_t i = 0; i < count; ++i)
    {
        crc = table[(crc ^ bytes[i]) & 0xffu] ^ (crc >> 8);
    }
    return ~crc;
}

static unsigned char paeth(unsigned char a, unsigned char b, unsigned char c)
{
    const int p = (int)a + b - c;
    const int pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

void litryn_png_filter_row(const unsigned char *row, const unsigned char *above, size_t length,
                           size_t bpp, unsigned char *trial, unsigned char *out)
{
    uint64_t best = UINT64_MAX;
    for (unsigned type = 0; type < 5; ++type)
    {
        uint64_t sum = 0;
        trial[0] = (unsigned char)type;
        for (size_t i = 0; i < length; ++i)
        {
            const unsigned char a = i >= bpp ? row[i - bpp] : 0;
            const unsigned char b = above[i];
            const unsigned char c = i >= bpp ? above[i - bpp] : 0;
            const unsigned char predicted = type == 0   ? 0
                                            : type == 1 ? a
                                            : type == 2 ? b
                                            : type == 3 ? (unsigned char)((a + b) / 2)
                                                        : paeth(a, b, c);
            const unsigned char v = (unsigned char)(row[i] - predicted);
            trial[i + 1] = v;
            sum += v < 128 ? v : 256u - v;
        }
        if (sum < best)
        {
            best = sum;
            memcpy(out, trial, length + 1);
        }
    }
}
