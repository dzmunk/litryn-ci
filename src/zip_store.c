#include "zip_store.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The reflected polynomial 0xEDB88320 a nibble at a time: 16 entries, two lookups a byte. */
static const uint32_t crc_nibbles[16] = {0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
                                         0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
                                         0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
                                         0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu};

uint32_t litryn_zip_crc32(uint32_t crc, const unsigned char *bytes, size_t length)
{
    crc = ~crc;
    for (size_t i = 0; i < length; ++i)
    {
        crc ^= bytes[i];
        crc = (crc >> 4) ^ crc_nibbles[crc & 15u];
        crc = (crc >> 4) ^ crc_nibbles[crc & 15u];
    }
    return ~crc;
}

#define ZIP_LOCAL 30u
#define ZIP_CENTRAL 46u
#define ZIP_END 22u
#define ZIP64_END 56u
#define ZIP64_LOCATOR 20u
#define ZIP_DATE 0x0021u /* 1980-01-01: day 1, month 1, year 0 from 1980. */
#define ZIP_FULL UINT32_C(0xffffffff)

static bool wide(uint64_t value)
{
    return value >= ZIP_FULL;
}

static void le16(unsigned char **at, unsigned value)
{
    (*at)[0] = (unsigned char)(value & 0xffu);
    (*at)[1] = (unsigned char)(value >> 8 & 0xffu);
    *at += 2;
}

static void le32(unsigned char **at, uint64_t value)
{
    for (int i = 0; i < 4; ++i)
    {
        (*at)[i] = (unsigned char)(value >> (8 * i) & 0xffu);
    }
    *at += 4;
}

static void le64(unsigned char **at, uint64_t value)
{
    for (int i = 0; i < 8; ++i)
    {
        (*at)[i] = (unsigned char)(value >> (8 * i) & 0xffu);
    }
    *at += 8;
}

/* Adds `b` to *a, false when the sum passes SIZE_MAX. */
static bool add(size_t *a, size_t b)
{
    if (b > SIZE_MAX - *a)
    {
        return false;
    }
    *a += b;
    return true;
}

/* An entry's general purpose flags: bit 11 when its name is not ASCII (it is UTF-8). */
static unsigned name_flags(const char *name, size_t length)
{
    for (size_t i = 0; i < length; ++i)
    {
        if ((unsigned char)name[i] >= 0x80)
        {
            return 1u << 11;
        }
    }
    return 0;
}

litryn_result litryn_zip_store(const litryn_zip_entry *entries, size_t count, litryn_vector *out)
{
    if (!out || out->element_size != 1 || (count && !entries))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* Every offset is known before anything is written: the archive is sized first. */
    size_t total = 0;
    size_t central = 0;
    uint64_t offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_zip_entry *e = &entries[i];
        const size_t name = e->name ? strlen(e->name) : 0;
        if (!name || name > 0xffffu || (e->length && !e->bytes))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        const bool big = wide(e->length);
        const size_t local = ZIP_LOCAL + name + (big ? 20u : 0u);
        const size_t extra = (big ? 16u : 0u) + (wide(offset) ? 8u : 0u);
        if (!add(&total, local) || !add(&total, e->length) ||
            !add(&central, ZIP_CENTRAL + name + (extra ? 4u + extra : 0u)))
        {
            return LITRYN_ERROR_LIMIT;
        }
        offset = total;
    }
    const uint64_t directory_at = total;
    const bool zip64 = count >= 0xffffu || wide(directory_at) || wide(central);
    if (!add(&total, central) || !add(&total, ZIP_END + (zip64 ? ZIP64_END + ZIP64_LOCATOR : 0u)) ||
        total > SIZE_MAX - out->length)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const size_t was = out->length;
    const litryn_result r = litryn_vector_reserve_exact(out, was + total);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *const start = (unsigned char *)out->data + was;
    unsigned char *at = start;
    /* The local headers and data, then the central directory, its CRCs computed again rather
     * than held. */
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_zip_entry *e = &entries[i];
        const size_t name = strlen(e->name);
        const bool big = wide(e->length);
        const uint32_t crc = litryn_zip_crc32(0, e->bytes, e->length);
        le32(&at, 0x04034b50u);
        le16(&at, big ? 45u : 10u);
        le16(&at, name_flags(e->name, name));
        le16(&at, 0); /* Stored. */
        le16(&at, 0);
        le16(&at, ZIP_DATE);
        le32(&at, crc);
        le32(&at, big ? ZIP_FULL : e->length);
        le32(&at, big ? ZIP_FULL : e->length);
        le16(&at, (unsigned)name);
        le16(&at, big ? 20u : 0u);
        memcpy(at, e->name, name);
        at += name;
        if (big)
        {
            le16(&at, 1);
            le16(&at, 16);
            le64(&at, e->length);
            le64(&at, e->length);
        }
        if (e->length)
        {
            memcpy(at, e->bytes, e->length);
            at += e->length;
        }
    }
    offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_zip_entry *e = &entries[i];
        const size_t name = strlen(e->name);
        const bool big = wide(e->length);
        const bool far = wide(offset);
        const unsigned extra = (big ? 16u : 0u) + (far ? 8u : 0u);
        const unsigned version = big || far ? 45u : 10u;
        le32(&at, 0x02014b50u);
        le16(&at, version);
        le16(&at, version);
        le16(&at, name_flags(e->name, name));
        le16(&at, 0);
        le16(&at, 0);
        le16(&at, ZIP_DATE);
        le32(&at, litryn_zip_crc32(0, e->bytes, e->length));
        le32(&at, big ? ZIP_FULL : e->length);
        le32(&at, big ? ZIP_FULL : e->length);
        le16(&at, (unsigned)name);
        le16(&at, extra ? extra + 4u : 0u);
        le16(&at, 0); /* Comment. */
        le16(&at, 0); /* Disk. */
        le16(&at, 0); /* Internal attributes. */
        le32(&at, 0); /* External attributes. */
        le32(&at, far ? ZIP_FULL : offset);
        memcpy(at, e->name, name);
        at += name;
        if (extra)
        {
            le16(&at, 1);
            le16(&at, extra);
            if (big)
            {
                le64(&at, e->length);
                le64(&at, e->length);
            }
            if (far)
            {
                le64(&at, offset);
            }
        }
        offset += ZIP_LOCAL + name + (big ? 20u : 0u) + (uint64_t)e->length;
    }
    if (zip64)
    {
        const uint64_t end_at = directory_at + central;
        le32(&at, 0x06064b50u);
        le64(&at, ZIP64_END - 12u);
        le16(&at, 45);
        le16(&at, 45);
        le32(&at, 0);
        le32(&at, 0);
        le64(&at, count);
        le64(&at, count);
        le64(&at, central);
        le64(&at, directory_at);
        le32(&at, 0x07064b50u);
        le32(&at, 0);
        le64(&at, end_at);
        le32(&at, 1);
    }
    le32(&at, 0x06054b50u);
    le16(&at, 0);
    le16(&at, 0);
    le16(&at, count >= 0xffffu ? 0xffffu : (unsigned)count);
    le16(&at, count >= 0xffffu ? 0xffffu : (unsigned)count);
    le32(&at, wide(central) ? ZIP_FULL : central);
    le32(&at, wide(directory_at) ? ZIP_FULL : directory_at);
    le16(&at, 0);
    if ((size_t)(at - start) != total)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT; /* Sized and written apart: never reached. */
    }
    out->length = was + total;
    return LITRYN_OK;
}
