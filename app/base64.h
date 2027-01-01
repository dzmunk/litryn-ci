#ifndef LITRYN_BASE64_H
#define LITRYN_BASE64_H

#include <stdbool.h>
#include <stddef.h>

/* Byte strings carried in HTML and MCP. Send complete padded base64 in bounded blocks. */
static inline bool litryn_base64_write(const unsigned char *bytes, size_t length,
                                       bool (*write)(void *, const void *, size_t), void *user)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char text[512];
    size_t used = 0;
    while (length)
    {
        const size_t n = length < 3 ? length : 3;
        const unsigned value = (unsigned)bytes[0] << 16 | (n > 1 ? (unsigned)bytes[1] << 8 : 0u) |
                               (n > 2 ? (unsigned)bytes[2] : 0u);
        text[used++] = alphabet[value >> 18 & 63u];
        text[used++] = alphabet[value >> 12 & 63u];
        text[used++] = n > 1 ? alphabet[value >> 6 & 63u] : '=';
        text[used++] = n > 2 ? alphabet[value & 63u] : '=';
        bytes += n;
        length -= n;
        if (used == sizeof(text) || !length)
        {
            if (!write(user, text, used))
            {
                return false;
            }
            used = 0;
        }
    }
    return true;
}

#endif
