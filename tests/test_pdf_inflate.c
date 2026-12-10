#include "pdf.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* The placed-PDF reader's inflater (pdf.h) held to the pinned zlib 1.3.2: streams zlib's deflate
 * writes at every level, strategy, window and memory level, over random, repetitive and text-like
 * data, inflate to the same bytes; corrupted streams are accepted by both with the same bytes, or
 * refused by both. Built with the raster provider, which carries zlib. */

static voidpf zalloc(voidpf opaque, uInt items, uInt size)
{
    (void)opaque;
    return calloc(items, size);
}

static void zfree(voidpf opaque, voidpf address)
{
    (void)opaque;
    free(address);
}

static uint64_t state = UINT64_C(0x9e3779b97f4a7c15);

static uint64_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static size_t compress_with(const unsigned char *in, size_t n, unsigned char *out, size_t cap,
                            int level, int strategy, int bits, int memory)
{
    z_stream z = {.zalloc = zalloc, .zfree = zfree};
    CHECK(deflateInit2(&z, level, Z_DEFLATED, bits, memory, strategy) == Z_OK);
    z.next_in = (Bytef *)(uintptr_t)in;
    z.avail_in = (uInt)n;
    z.next_out = out;
    z.avail_out = (uInt)cap;
    CHECK(deflate(&z, Z_FINISH) == Z_STREAM_END);
    const size_t written = z.total_out;
    CHECK(deflateEnd(&z) == Z_OK);
    return written;
}

/* zlib's own verdict: the stream's bytes when it ends, else refused. */
static bool zlib_inflate(const unsigned char *in, size_t n, unsigned char *out, size_t cap,
                         size_t *written)
{
    z_stream z = {.zalloc = zalloc, .zfree = zfree};
    CHECK(inflateInit(&z) == Z_OK);
    z.next_in = (Bytef *)(uintptr_t)in;
    z.avail_in = (uInt)n;
    z.next_out = out;
    z.avail_out = (uInt)cap;
    const int r = inflate(&z, Z_FINISH);
    *written = z.total_out;
    inflateEnd(&z);
    return r == Z_STREAM_END;
}

static void fill(unsigned char *data, size_t n, unsigned kind)
{
    static const char *const words[] = {
        "q ",           "Q\n",  "0 0 m ",   "re f\n", "BT /F1 12 Tf ",
        "(LITRYN) Tj ", "ET\n", "1 0 0 1 ", "cm\n",   "0.5 g "};
    for (size_t k = 0; k < n;)
    {
        if (kind == 0)
        {
            data[k++] = (unsigned char)next();
        }
        else if (kind == 1)
        {
            data[k] = (unsigned char)(k % 7 == 0 ? next() : data[k ? k - 1 : 0]);
            ++k;
        }
        else
        {
            const char *w = words[next() % 10];
            for (size_t c = 0; w[c] && k < n; ++c)
            {
                data[k++] = (unsigned char)w[c];
            }
        }
    }
}

int main(void)
{
    static unsigned char data[1 << 17];
    static unsigned char packed[(1 << 17) + 1024];
    static unsigned char ours[1 << 17];
    static unsigned char theirs[1 << 17];
    static const int strategies[] = {Z_DEFAULT_STRATEGY, Z_FILTERED, Z_HUFFMAN_ONLY, Z_RLE,
                                     Z_FIXED};
    size_t streams = 0;
    size_t agreed = 0;
    for (unsigned round = 0; round < 400; ++round)
    {
        const size_t n = (size_t)(next() % (round % 20 == 0 ? sizeof(data) : 8192));
        fill(data, n, round % 3);
        const int level = (int)(round % 10);
        const int strategy = strategies[(round / 10) % 5];
        const int bits = 9 + (int)(next() % 7);
        const int memory = 1 + (int)(next() % 9);
        const size_t m =
            compress_with(data, n, packed, sizeof(packed), level, strategy, bits, memory);
        size_t written = 0;
        CHECK(litryn_pdf_inflate(packed, m, ours, sizeof(ours), &written) == LITRYN_OK);
        CHECK(written == n && !memcmp(ours, data, n));
        if (n)
        {
            CHECK(litryn_pdf_inflate(packed, m, ours, n - 1, &written) == LITRYN_ERROR_LIMIT);
        }
        ++streams;
        /* Then corrupted: bytes flipped or replaced, or the stream cut. Both agree. */
        for (unsigned c = 0; c < 20 && m > 2; ++c)
        {
            static unsigned char bad[sizeof(packed)];
            memcpy(bad, packed, m);
            size_t size = m;
            const uint64_t v = next();
            if (v % 3 == 0)
            {
                size = 2 + (size_t)(v >> 8) % (m - 2);
            }
            else
            {
                const size_t at = 2 + (size_t)(v >> 8) % (m - 2);
                bad[at] = v % 3 == 1 ? (unsigned char)(bad[at] ^ (1u << (v >> 40) % 8))
                                     : (unsigned char)(v >> 48);
            }
            size_t a = 0;
            size_t b = 0;
            const bool mine = litryn_pdf_inflate(bad, size, ours, sizeof(ours), &a) == LITRYN_OK;
            const bool zlibs = zlib_inflate(bad, size, theirs, sizeof(theirs), &b);
            CHECK(mine == zlibs);
            CHECK(!mine || (a == b && !memcmp(ours, theirs, a)));
            ++agreed;
        }
    }
    printf("PASS pdf inflate: %zu zlib streams inflated exactly, %zu corrupted ones judged as "
           "zlib judges them\n",
           streams, agreed);
    return 0;
}
