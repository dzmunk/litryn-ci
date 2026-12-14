#include "resource_digest.h"

#include <stdint.h>
#include <string.h>

/* Byte-oriented SHA-256 from the operations, constants and padding specified by
 * RFC 6234 sections 4.1, 5.1, 6.1 and 6.2. This one-shot resource operation has
 * no streaming context, partial-bit inputs, keyed hashes or platform backend. */
static uint32_t rotate(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32 - n));
}

static void compress(uint32_t state[8], const unsigned char block[64])
{
    static const uint32_t constants[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t words[64];
    for (size_t i = 0; i < 16; ++i)
    {
        const unsigned char *p = block + i * 4;
        words[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }
    for (size_t i = 16; i < 64; ++i)
    {
        const uint32_t x = words[i - 15];
        const uint32_t y = words[i - 2];
        words[i] = words[i - 16] + (rotate(x, 7) ^ rotate(x, 18) ^ (x >> 3)) + words[i - 7] +
                   (rotate(y, 17) ^ rotate(y, 19) ^ (y >> 10));
    }
    uint32_t work[8];
    memcpy(work, state, sizeof(work));
    for (size_t i = 0; i < 64; ++i)
    {
        const uint32_t e = work[4];
        const uint32_t a = work[0];
        const uint32_t first = work[7] + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) +
                               ((e & work[5]) ^ (~e & work[6])) + constants[i] + words[i];
        const uint32_t second = (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) +
                                ((a & work[1]) ^ (a & work[2]) ^ (work[1] & work[2]));
        for (size_t j = 7; j > 0; --j)
        {
            work[j] = work[j - 1];
        }
        work[4] += first;
        work[0] = first + second;
    }
    for (size_t i = 0; i < 8; ++i)
    {
        state[i] += work[i];
    }
}

litryn_result litryn_resource_digest(const unsigned char *bytes, size_t count,
                                     unsigned char output[32])
{
    if ((bytes == NULL && count != 0) || output == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
#if SIZE_MAX > (UINT64_MAX / 8)
    if (count > UINT64_MAX / 8)
    {
        return LITRYN_ERROR_LIMIT;
    }
#endif
    uint32_t state[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                         0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t cursor = 0;
    while (count - cursor >= 64)
    {
        compress(state, bytes + cursor);
        cursor += 64;
    }
    unsigned char tail[128] = {0};
    const size_t remainder = count - cursor;
    if (remainder != 0)
    {
        memcpy(tail, bytes + cursor, remainder);
    }
    tail[remainder] = 0x80;
    const size_t end = remainder < 56 ? 64 : 128;
    const uint64_t bits = (uint64_t)count * 8;
    for (size_t i = 0; i < 8; ++i)
    {
        tail[end - 1 - i] = (unsigned char)(bits >> (i * 8));
    }
    compress(state, tail);
    if (end == 128)
    {
        compress(state, tail + 64);
    }
    for (size_t i = 0; i < 32; ++i)
    {
        output[i] = (unsigned char)(state[i / 4] >> (24 - (i % 4) * 8));
    }
    return LITRYN_OK;
}
