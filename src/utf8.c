#include "utf8.h"
#include "eight_bytes.h"

static bool sequence_valid(const unsigned char *bytes, size_t length)
{
    if (length == 1)
    {
        return bytes[0] < 0x80u;
    }
    for (size_t i = 1; i < length; ++i)
    {
        if ((bytes[i] & 0xc0u) != 0x80u)
        {
            return false;
        }
    }
    if (length == 2)
    {
        return bytes[0] >= 0xc2u && bytes[0] <= 0xdfu;
    }
    if (length == 3)
    {
        return bytes[0] >= 0xe0u && bytes[0] <= 0xefu && !(bytes[0] == 0xe0u && bytes[1] < 0xa0u) &&
               !(bytes[0] == 0xedu && bytes[1] >= 0xa0u);
    }
    return length == 4 && bytes[0] >= 0xf0u && bytes[0] <= 0xf4u &&
           !(bytes[0] == 0xf0u && bytes[1] < 0x90u) && !(bytes[0] == 0xf4u && bytes[1] >= 0x90u);
}

static size_t sequence_length(unsigned char first)
{
    if (first < 0x80u)
    {
        return 1;
    }
    if (first >= 0xc2u && first <= 0xdfu)
    {
        return 2;
    }
    if (first >= 0xe0u && first <= 0xefu)
    {
        return 3;
    }
    if (first >= 0xf0u && first <= 0xf4u)
    {
        return 4;
    }
    return 0;
}

/* Shared strict scalar rules; true means one complete scalar. Dense count/emit
 * and rank-free query traversal remain independent consumers. */
bool litryn_utf8_decode_byte(litryn_utf8_decoder *decoder, unsigned char byte)
{
    if (decoder->have == 0)
    {
        decoder->need = sequence_length(byte);
        if (decoder->need == 0)
        {
            decoder->valid = false;
            return false;
        }
    }
    else if ((byte & 0xc0u) != 0x80u)
    {
        decoder->valid = false;
        return false;
    }
    if (decoder->have >= sizeof(decoder->bytes))
    {
        decoder->valid = false;
        return false;
    }
    decoder->bytes[decoder->have++] = byte;
    if (decoder->have != decoder->need)
    {
        return false;
    }
    if (!sequence_valid(decoder->bytes, decoder->need))
    {
        decoder->valid = false;
        return false;
    }
    decoder->have = 0;
    decoder->need = 0;
    return true;
}

litryn_u32 litryn_utf8_scalar_of(const unsigned char *bytes, size_t length)
{
    litryn_u32 value = bytes[0];
    if (length > 1)
    {
        value &= (UINT32_C(1) << (7 - length)) - 1;
        for (size_t i = 1; i < length; ++i)
        {
            value = (value << 6) | (bytes[i] & 0x3fu);
        }
    }
    return value;
}

litryn_u32 litryn_utf8_decoded_scalar(const litryn_utf8_decoder *decoder)
{
    return litryn_utf8_scalar_of(decoder->bytes, sequence_length(decoder->bytes[0]));
}

size_t litryn_utf8_encode_scalar(litryn_u32 scalar, unsigned char bytes[4])
{
    if (scalar > 0x10ffffu || (scalar >= 0xd800u && scalar <= 0xdfffu))
    {
        return 0;
    }
    if (scalar < 0x80u)
    {
        bytes[0] = (unsigned char)scalar;
        return 1;
    }
    const size_t length = scalar < 0x800u ? 2u : scalar < 0x10000u ? 3u : 4u;
    for (size_t i = length; i-- > 1;)
    {
        bytes[i] = (unsigned char)(0x80u | (scalar & 0x3fu));
        scalar >>= 6;
    }
    bytes[0] = (unsigned char)((length == 2 ? 0xc0u : length == 3 ? 0xe0u : 0xf0u) | scalar);
    return length;
}

size_t litryn_utf8_scalar_at(const unsigned char *bytes, size_t length)
{
    const size_t need = length ? sequence_length(bytes[0]) : 0;
    return need && need <= length && sequence_valid(bytes, need) ? need : 0;
}

size_t litryn_utf8_malformed_at(const unsigned char *bytes, size_t length)
{
    size_t run = 0;
    while (run < length && !litryn_utf8_scalar_at(bytes + run, length - run))
    {
        ++run;
    }
    return run;
}

size_t litryn_utf8_text_at(const unsigned char *bytes, size_t length)
{
    const size_t scalar = litryn_utf8_scalar_at(bytes, length);
    const bool control =
        scalar == 1 ? bytes[0] == 0x7fu || (bytes[0] < 0x20u && bytes[0] != '\t' &&
                                            bytes[0] != '\n' && bytes[0] != '\r')
                    : scalar == 2 && bytes[0] == 0xc2u && bytes[1] < 0xa0u && bytes[1] != 0x85u;
    return control ? 0 : scalar;
}

/* How many of eight bytes, with some past ASCII, are whole characters, each of one byte from a
 * space to a tilde or of two from U+00C0 on: all, or all but the last, which begins one; 0 where
 * there is another. */
static size_t pairs_among(uint64_t eight)
{
    const uint64_t top = LITRYN_EIGHT(0x80u);
    const uint64_t low = eight & LITRYN_EIGHT(0x7fu);
    const uint64_t shown = (low + LITRYN_EIGHT(0x60u)) & ~(low + LITRYN_EIGHT(1u));
    /* The bytes a longer character begins with, those of two bytes from U+00C0 on, and the bytes
     * that go on with one. */
    const uint64_t first = eight & eight << 1 & top;
    const uint64_t two = ~(eight << 2) & ((eight & LITRYN_EIGHT(0x1fu)) + LITRYN_EIGHT(0x7du));
    const uint64_t later = eight & ~(eight << 1) & top;
    return first << 8 != later || (first & ~two) || (~(eight | shown) & top)
               ? 0
               : 8 - (size_t)(first >> 63);
}

/* How many bytes `bytes` starts with that are such characters, as far as eight at a time tell. */
static size_t plain_ahead(const unsigned char *bytes, size_t length)
{
    size_t at = 0;
    for (size_t whole = 8; whole && length - at >= 8; at += whole)
    {
        const uint64_t eight = litryn_eight_bytes(bytes + at);
        if (litryn_eight_high(eight))
        {
            whole = pairs_among(litryn_eight_in_order(bytes + at));
        }
        else
        {
            whole = litryn_eight_high(eight + LITRYN_EIGHT(1u)) || litryn_eight_below(eight, ' ')
                        ? 0
                        : 8;
        }
    }
    return at;
}

/* How many bytes `bytes` starts with that are characters of a kind, all of plain_ahead's among
 * them: `one` tells the bytes of the first, 0 for another. */
static size_t characters_of(const unsigned char *bytes, size_t length,
                            size_t (*one)(const unsigned char *bytes, size_t length))
{
    size_t at = 0;
    for (size_t character = 1; character && at < length;)
    {
        at += plain_ahead(bytes + at, length - at);
        const size_t near = length - at < 8 ? length : at + 8;
        for (character = 1; character && at < near; at += character)
        {
            character = one(bytes + at, length - at);
        }
    }
    return at;
}

size_t litryn_utf8_well_formed_length(const unsigned char *bytes, size_t length)
{
    return characters_of(bytes, length, litryn_utf8_scalar_at);
}

size_t litryn_utf8_text_length(const unsigned char *bytes, size_t length)
{
    return characters_of(bytes, length, litryn_utf8_text_at);
}

/* The bytes of the character of text `bytes` starts with, or 0 when it starts with none or with one
 * that ends a line. */
static size_t set_at(const unsigned char *bytes, size_t length)
{
    return litryn_utf8_line_end_at(bytes, length) ? 0 : litryn_utf8_text_at(bytes, length);
}

size_t litryn_utf8_set_length(const unsigned char *bytes, size_t length)
{
    return characters_of(bytes, length, set_at);
}

size_t litryn_utf8_no_text_at(const unsigned char *bytes, size_t length)
{
    size_t run = 0;
    while (run < length && !litryn_utf8_text_at(bytes + run, length - run))
    {
        ++run;
    }
    return run;
}

size_t litryn_utf8_shown_at(const unsigned char *bytes, size_t length, const unsigned char **shown,
                            size_t *count)
{
    static const unsigned char replacement[3] = {0xefu, 0xbfu, 0xbdu};
    const size_t run = litryn_utf8_no_text_at(bytes, length);
    *shown = run ? replacement : bytes;
    *count = run ? sizeof(replacement) : litryn_utf8_text_at(bytes, length);
    return run ? run : *count;
}

size_t litryn_utf8_line_end_at(const unsigned char *bytes, size_t length)
{
    if (length >= 2 && bytes[0] == 0xc2u && bytes[1] == 0x85u)
    {
        return 2;
    }
    return length >= 3 && bytes[0] == 0xe2u && bytes[1] == 0x80u &&
                   (bytes[2] == 0xa8u || bytes[2] == 0xa9u)
               ? 3
               : 0;
}
