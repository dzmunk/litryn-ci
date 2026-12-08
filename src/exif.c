#include "exif.h"

#include <stdbool.h>
#include <stdint.h>

static unsigned u16(const unsigned char *p, bool little)
{
    return little ? (unsigned)p[0] | ((unsigned)p[1] << 8) : ((unsigned)p[0] << 8) | p[1];
}

static uint32_t u32(const unsigned char *p, bool little)
{
    return little ? (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                        ((uint32_t)p[3] << 24)
                  : ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
                        (uint32_t)p[3];
}

unsigned litryn_exif_orientation(const unsigned char *p, size_t n)
{
    if (!p || n < 8)
    {
        return 1;
    }
    const bool little = p[0] == 'I' && p[1] == 'I';
    if ((!little && !(p[0] == 'M' && p[1] == 'M')) || u16(p + 2, little) != 42)
    {
        return 1;
    }
    const uint32_t ifd = u32(p + 4, little);
    if (ifd > n || n - ifd < 2)
    {
        return 1;
    }
    const unsigned entries = u16(p + ifd, little);
    if ((n - ifd - 2) / 12 < entries)
    {
        return 1;
    }
    for (unsigned e = 0; e < entries; ++e)
    {
        const unsigned char *q = p + ifd + 2 + 12 * (size_t)e;
        if (u16(q, little) == 0x0112 && u16(q + 2, little) == 3 && u32(q + 4, little) == 1)
        {
            const unsigned value = u16(q + 8, little);
            return value >= 1 && value <= 8 ? value : 1;
        }
    }
    return 1;
}

/* IFD0's entry for `tag`, of `type` and count 1: its 12 bytes, or NULL. */
static const unsigned char *ifd0_entry(const unsigned char *p, size_t n, bool *little, unsigned tag,
                                       unsigned type)
{
    if (!p || n < 8)
    {
        return NULL;
    }
    *little = p[0] == 'I' && p[1] == 'I';
    if ((!*little && !(p[0] == 'M' && p[1] == 'M')) || u16(p + 2, *little) != 42)
    {
        return NULL;
    }
    const uint32_t ifd = u32(p + 4, *little);
    if (ifd > n || n - ifd < 2)
    {
        return NULL;
    }
    const unsigned entries = u16(p + ifd, *little);
    if ((n - ifd - 2) / 12 < entries)
    {
        return NULL;
    }
    for (unsigned e = 0; e < entries; ++e)
    {
        const unsigned char *q = p + ifd + 2 + 12 * (size_t)e;
        if (u16(q, *little) == tag)
        {
            return u16(q + 2, *little) == type && u32(q + 4, *little) == 1 ? q : NULL;
        }
    }
    return NULL;
}

/* A RATIONAL entry's value, both parts above zero. */
static bool rational(const unsigned char *p, size_t n, unsigned tag, uint32_t out[2])
{
    bool little = false;
    const unsigned char *q = ifd0_entry(p, n, &little, tag, 5);
    if (!q)
    {
        return false;
    }
    const uint32_t at = u32(q + 8, little);
    if (at > n || n - at < 8)
    {
        return false;
    }
    out[0] = u32(p + at, little);
    out[1] = u32(p + at + 4, little);
    return out[0] && out[1];
}

bool litryn_exif_resolution(const unsigned char *p, size_t n, litryn_image_resolution *out)
{
    litryn_image_resolution r = {0};
    if (!out || !rational(p, n, 0x011A, r.x) || !rational(p, n, 0x011B, r.y))
    {
        return false;
    }
    bool little = false;
    const unsigned char *unit = ifd0_entry(p, n, &little, 0x0128, 3);
    const unsigned value = unit ? u16(unit + 8, little) : 2;
    if (value != 2 && value != 3)
    {
        return false;
    }
    r.unit = value - 1;
    *out = r;
    return true;
}

/* The value of `name` in XMP text: an attribute's quoted value or an element's text, its bytes in
 * [*start, *end). */
static bool xmp_value(const unsigned char *t, size_t n, const char *name, size_t *start,
                      size_t *end)
{
    size_t k = 0;
    while (name[k])
    {
        ++k;
    }
    for (size_t i = 0; i + k < n; ++i)
    {
        size_t m = 0;
        while (m < k && t[i + m] == (unsigned char)name[m])
        {
            ++m;
        }
        if (m < k)
        {
            continue;
        }
        size_t at = i + k;
        if (t[at] == '=')
        {
            /* An attribute: ="value" or ='value'. */
            if (at + 1 >= n || (t[at + 1] != '"' && t[at + 1] != '\''))
            {
                continue;
            }
            const unsigned char quote = t[at + 1];
            size_t close = at + 2;
            while (close < n && t[close] != quote)
            {
                ++close;
            }
            if (close == n)
            {
                return false;
            }
            *start = at + 2;
            *end = close;
            return true;
        }
        if (t[at] == '>' && i > 0 && t[i - 1] == '<')
        {
            /* An element: <name>value< . */
            size_t close = at + 1;
            while (close < n && t[close] != '<')
            {
                ++close;
            }
            if (close == n)
            {
                return false;
            }
            *start = at + 1;
            *end = close;
            return true;
        }
    }
    return false;
}

/* A whole number of at most nine digits, from *at. */
static bool digits(const unsigned char *t, size_t end, size_t *at, uint32_t *out)
{
    uint32_t v = 0;
    size_t count = 0;
    while (*at < end && t[*at] >= '0' && t[*at] <= '9' && count < 9)
    {
        v = v * 10 + (uint32_t)(t[*at] - '0');
        ++*at;
        ++count;
    }
    *out = v;
    return count && !(*at < end && t[*at] >= '0' && t[*at] <= '9');
}

/* An XMP rational: "n/d" or "n", both above zero. */
static bool xmp_rational(const unsigned char *t, size_t n, const char *name, uint32_t out[2])
{
    size_t at, end;
    if (!xmp_value(t, n, name, &at, &end) || !digits(t, end, &at, &out[0]))
    {
        return false;
    }
    out[1] = 1;
    if (at < end && t[at] == '/')
    {
        ++at;
        if (!digits(t, end, &at, &out[1]))
        {
            return false;
        }
    }
    return at == end && out[0] && out[1];
}

bool litryn_xmp_resolution(const unsigned char *t, size_t n, litryn_image_resolution *out)
{
    litryn_image_resolution r = {0};
    if (!out || !t || !xmp_rational(t, n, "tiff:XResolution", r.x) ||
        !xmp_rational(t, n, "tiff:YResolution", r.y))
    {
        return false;
    }
    uint32_t unit = 2;
    size_t at, end;
    if (xmp_value(t, n, "tiff:ResolutionUnit", &at, &end) &&
        (!digits(t, end, &at, &unit) || at != end))
    {
        return false;
    }
    if (unit != 2 && unit != 3)
    {
        return false;
    }
    r.unit = unit - 1;
    *out = r;
    return true;
}
