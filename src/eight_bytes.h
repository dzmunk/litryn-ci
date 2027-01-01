#ifndef LITRYN_EIGHT_BYTES_H
#define LITRYN_EIGHT_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Eight bytes of a text at a time, for a loop that finds in most of them none of what it looks
 * for: each question is one of all eight, and where the answer is yes the loop reads each. */

/* `n` in each of the eight. */
#define LITRYN_EIGHT(n) (UINT64_C(0x0101010101010101) * (n))

static inline uint64_t litryn_eight_bytes(const unsigned char *bytes)
{
    uint64_t eight;
    memcpy(&eight, bytes, sizeof(eight));
    return eight;
}

/* The same with the first of them in the lowest bits, whatever order the machine reads them in
 * (written out, since compilers know it for one read then). */
static inline uint64_t litryn_eight_in_order(const unsigned char *b)
{
    return (uint64_t)b[0] | (uint64_t)b[1] << 8 | (uint64_t)b[2] << 16 | (uint64_t)b[3] << 24 |
           (uint64_t)b[4] << 32 | (uint64_t)b[5] << 40 | (uint64_t)b[6] << 48 |
           (uint64_t)b[7] << 56;
}

/* Whether one is below `n`, which is 1 to 128. */
static inline bool litryn_eight_below(uint64_t eight, unsigned char n)
{
    return ((eight - LITRYN_EIGHT(n)) & ~eight & LITRYN_EIGHT(0x80u)) != 0;
}

/* Whether one is past ASCII. */
static inline bool litryn_eight_high(uint64_t eight)
{
    return (eight & LITRYN_EIGHT(0x80u)) != 0;
}

/* The top bit of each that is `byte`, and no other. */
static inline uint64_t litryn_eight_are(uint64_t eight, unsigned char byte)
{
    const uint64_t other = eight ^ LITRYN_EIGHT(byte);
    const uint64_t low = LITRYN_EIGHT(0x7fu);
    return ~(((other & low) + low) | other | low);
}

/* How many bytes `bytes` starts with that are words and the single spaces between them, as far as
 * eight at a time tell: up to a tab, a line's end, two spaces or one whose next byte is not here.
 */
static inline size_t litryn_eight_words(const unsigned char *bytes, size_t length)
{
    size_t at = 0;
    while (length - at >= 8)
    {
        const uint64_t eight = litryn_eight_bytes(bytes + at);
        const uint64_t spaces = litryn_eight_are(eight, ' ');
        if (litryn_eight_below(eight, ' ') || (spaces & spaces >> 8))
        {
            break;
        }
        at += bytes[at + 7] == ' ' ? 7 : 8;
    }
    return at;
}

#endif
