#include "utf8.h"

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

litryn_u32 litryn_utf8_decoded_scalar(const litryn_utf8_decoder *decoder)
{
    const size_t length = sequence_length(decoder->bytes[0]);
    litryn_u32 value = decoder->bytes[0];
    if (length > 1)
    {
        value &= (UINT32_C(1) << (7 - length)) - 1;
        for (size_t i = 1; i < length; ++i)
        {
            value = (value << 6) | (decoder->bytes[i] & 0x3fu);
        }
    }
    return value;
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
