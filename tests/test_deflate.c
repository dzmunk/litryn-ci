#include "deflate.h"
#include "pdf.h"
#include "resource_digest.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef LITRYN_TEST_ZLIB
#define LITRYN_TEST_ZLIB 0
#endif
#if LITRYN_TEST_ZLIB
#include <zlib.h>
#endif

/* The in-tree compressor (deflate.h). Every stream it makes inflates to exactly its input by
 * core's inflater (pdf.h) and, built with the raster provider, by the pinned zlib 1.3.2 too; it is
 * the same however its input is split into writes, whatever streams the state made before, on
 * every platform (a pinned digest of a corpus), and whatever longest stream the state was made
 * for (a state sized to its streams makes the full state's bytes); a failed sink abandons only its
 * stream and a failed allocation leaves nothing. With the provider, `fuzz` runs random inputs and
 * splits, and `bench FILE...` times it against zlib's level 6 on each file (and prints a digest of
 * what it made, which a state sized to each file makes too). */

typedef struct buffer
{
    unsigned char *data;
    size_t length, capacity, calls, fail_at;
} buffer;

static litryn_result collect(void *context, const unsigned char *bytes, size_t count)
{
    buffer *b = context;
    ++b->calls;
    if (b->fail_at && b->calls == b->fail_at)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (b->length + count > b->capacity)
    {
        size_t capacity = b->capacity ? b->capacity : 4096;
        while (capacity < b->length + count)
        {
            capacity *= 2;
        }
        unsigned char *grown = realloc(b->data, capacity);
        CHECK(grown);
        b->data = grown;
        b->capacity = capacity;
    }
    memcpy(b->data + b->length, bytes, count);
    b->length += count;
    return LITRYN_OK;
}

static void reset(buffer *b)
{
    b->length = 0;
    b->calls = 0;
    b->fail_at = 0;
}

static uint64_t state = UINT64_C(0x2545f4914f6cdd1d);

static uint64_t next(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

/* Writes in[0, n) in pieces of `piece` bytes (each later piece of a random size when `piece` is
 * zero), the last write ending the stream. */
static litryn_result pack(litryn_deflate *d, const unsigned char *in, size_t n, size_t piece,
                          buffer *out)
{
    size_t at = 0;
    do
    {
        size_t take = piece ? piece : 1 + (size_t)(next() % 70000);
        take = n - at < take ? n - at : take;
        const litryn_result r =
            litryn_deflate_write(d, in + at, take, at + take == n, collect, out);
        if (r != LITRYN_OK)
        {
            return r;
        }
        at += take;
    } while (at < n);
    return LITRYN_OK;
}

enum
{
    KINDS = 9
};

/* Inputs: noise, one long run, PDF-like content, runs among noise, every byte value in turn, a
 * block repeated beyond and within the window, Fibonacci-skewed literals (a Huffman code deeper
 * than 15 bits unless limited), one distance only, and sparse noise in a run. */
static void make(unsigned kind, unsigned char *data, size_t n)
{
    static const char *const words[] = {"q ",
                                        "Q\n",
                                        "0 0 m ",
                                        "re f\n",
                                        "BT /F1 12 Tf ",
                                        "[<0012001A>-1.5<0003>]TJ\n",
                                        "ET\n",
                                        ".012 0 0 -.012 ",
                                        "1 0 0 1 72 0 cm ",
                                        "0 0 0 rg ",
                                        "/Span <<",
                                        "/MCID 4 >>\n",
                                        "BDC\n",
                                        "EMC\n",
                                        "<0041> <00660066>\n"};
    static const unsigned fibonacci[19] = {1,  1,   2,   3,   5,   8,   13,   21,   34,  55,
                                           89, 144, 233, 377, 610, 987, 1597, 2584, 4181};
    size_t k = 0;
    switch (kind)
    {
        case 0:
            for (; k < n; ++k)
            {
                data[k] = (unsigned char)(next() >> 24);
            }
            break;
        case 1:
            memset(data, 'a', n);
            break;
        case 2:
            while (k < n)
            {
                const char *w = words[next() % 15];
                for (size_t c = 0; w[c] && k < n; ++c)
                {
                    data[k++] = (unsigned char)w[c];
                }
                if (next() % 4 == 0 && k < n)
                {
                    data[k++] = (unsigned char)('0' + next() % 10);
                }
            }
            break;
        case 3:
            for (; k < n; ++k)
            {
                data[k] = (k / 300) % 2 ? (unsigned char)(next() >> 24) : (unsigned char)(k / 1000);
            }
            break;
        case 4:
            for (; k < n; ++k)
            {
                data[k] = (unsigned char)k;
            }
            break;
        case 5:
            for (; k < n; ++k)
            {
                const size_t period = (k / 200000) % 2 ? 20000 : 40000;
                data[k] = k < period ? (unsigned char)(next() >> 24) : data[k - period];
            }
            break;
        case 6:
            /* Symbol s appears fibonacci[s] times in each 10945 bytes, shuffled. */
            for (; k < n; ++k)
            {
                size_t r = (size_t)(next() % 10945), s = 0;
                while (r >= fibonacci[s])
                {
                    r -= fibonacci[s++];
                }
                data[k] = (unsigned char)(s * 13);
            }
            break;
        case 7:
            for (; k < n; ++k)
            {
                data[k] = (unsigned char)"xyz"[k % 3];
            }
            break;
        default:
            for (; k < n; ++k)
            {
                data[k] = next() % 97 == 0 ? (unsigned char)(next() >> 24) : 0;
            }
            break;
    }
}

static unsigned char *back;
static size_t back_capacity;

#if LITRYN_TEST_ZLIB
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
#endif

/* Inflates by core's inflater, and by zlib where linked, to exactly in[0, n). */
static void inflates_to(const buffer *packed, const unsigned char *in, size_t n)
{
    if (back_capacity < n + 1)
    {
        free(back);
        back_capacity = n + 1;
        back = malloc(back_capacity);
        CHECK(back);
    }
    size_t written = 0;
    CHECK(litryn_pdf_inflate(packed->data, packed->length, back, n + 1, &written) == LITRYN_OK);
    CHECK(written == n && !memcmp(back, in, n));
    if (n)
    {
        CHECK(litryn_pdf_inflate(packed->data, packed->length, back, n - 1, &written) ==
              LITRYN_ERROR_LIMIT);
    }
#if LITRYN_TEST_ZLIB
    z_stream z = {.zalloc = zalloc, .zfree = zfree};
    CHECK(inflateInit(&z) == Z_OK);
    z.next_in = (Bytef *)(uintptr_t)packed->data;
    z.avail_in = (uInt)packed->length;
    z.next_out = back;
    z.avail_out = (uInt)(n + 1);
    CHECK(inflate(&z, Z_FINISH) == Z_STREAM_END);
    CHECK(z.total_out == n && z.avail_in == 0 && !memcmp(back, in, n));
    CHECK(inflateEnd(&z) == Z_OK);
#endif
}

static litryn_deflate *made_for(litryn_deflate_mode mode, size_t longest)
{
    litryn_deflate *d = NULL;
    CHECK(litryn_deflate_create(litryn_allocator_system(), mode, longest, &d) == LITRYN_OK && d);
    CHECK(litryn_deflate_longest(d) >= longest);
    return d;
}

static litryn_deflate *made(litryn_deflate_mode mode)
{
    return made_for(mode, SIZE_MAX);
}

/* The state a writer keeps for a stream of n bytes: its own while it takes n, otherwise one made
 * for n in its place (text_svg_pdf.c's pdf_deflater). */
static litryn_deflate *grown(litryn_deflate *d, litryn_deflate_mode mode, size_t n)
{
    if (d && litryn_deflate_longest(d) >= n)
    {
        return d;
    }
    litryn_deflate_destroy(d);
    return made_for(mode, n);
}

static const size_t sizes[] = {0,     1,     2,     3,     63,    64,     65,     257,    4095,
                               4096,  4097,  8191,  8192,  8193,  16383,  16384,  16385,  32767,
                               32768, 32769, 65535, 65536, 65537, 100000, 300000, 1048576};

/* Every kind and size: inflates exactly, alike however split, on a fresh state and a used one,
 * full or sized to the stream, fresh or kept as a writer keeps it; a stream longer than a sized
 * state takes is refused and abandoned, the state then making the next stream as before. */
static void round_trips(litryn_deflate *used, unsigned char *data, buffer *whole, buffer *split,
                        size_t *streams)
{
    litryn_deflate *kept = NULL;
    for (unsigned kind = 0; kind < KINDS; ++kind)
    {
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
        {
            const size_t n = sizes[s];
            if (n > 300000 && kind != 1 && kind != 2 && kind != 5)
            {
                continue;
            }
            make(kind, data, n);
            litryn_deflate *fresh = made(LITRYN_DEFLATE_COMPRESS);
            reset(whole);
            CHECK(pack(fresh, data, n, n ? n : 1, whole) == LITRYN_OK);
            litryn_deflate_destroy(fresh);
            inflates_to(whole, data, n);
            if (kind == 0)
            {
                /* Noise is stored: a block's five bytes and its padding beyond the input. */
                CHECK(whole->length <= n + 6 * (n / 16000 + 1) + 6);
            }
            if (kind == 1 && n >= 65536)
            {
                CHECK(whole->length < n / 500);
            }
            litryn_deflate *sized = made_for(LITRYN_DEFLATE_COMPRESS, n);
            kept = grown(kept, LITRYN_DEFLATE_COMPRESS, n);
            static const size_t pieces[] = {1, 7, 4096, 65536, 100003};
            for (size_t p = 0; p < sizeof(pieces) / sizeof(pieces[0]); ++p)
            {
                if (pieces[p] == 1 && n > 70000)
                {
                    continue;
                }
                litryn_deflate *const states[] = {used, sized, kept};
                for (size_t k = 0; k < 3; ++k)
                {
                    reset(split);
                    CHECK(pack(states[k], data, n, pieces[p], split) == LITRYN_OK);
                    CHECK(split->length == whole->length &&
                          !memcmp(split->data, whole->data, whole->length));
                }
            }
            const size_t longest = litryn_deflate_longest(sized);
            if (longest < SIZE_MAX)
            {
                /* One byte more than it takes, in one write or at the last: refused, abandoned. */
                unsigned char *more = data + n;
                make(kind, more, longest + 1);
                reset(split);
                CHECK(pack(sized, more, longest + 1, longest + 1, split) ==
                      LITRYN_ERROR_INVALID_ARGUMENT);
                CHECK(litryn_deflate_write(sized, more, longest, false, collect, split) ==
                      LITRYN_OK);
                CHECK(litryn_deflate_write(sized, more, 1, true, collect, split) ==
                      LITRYN_ERROR_INVALID_ARGUMENT);
                reset(split);
                CHECK(pack(sized, data, n, n ? n : 1, split) == LITRYN_OK);
                CHECK(split->length == whole->length &&
                      !memcmp(split->data, whole->data, whole->length));
            }
            litryn_deflate_destroy(sized);
            ++*streams;
        }
    }
    litryn_deflate_destroy(kept);
}

/* A compressor adds about fifteen bytes per byte of capacity to its tables. A stored stream
 * has a block of at most 65,535 bytes and at most one KiB for framing and state. */
static void proportional(void)
{
    const size_t full = litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, SIZE_MAX);
    const size_t least = litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, 0);
    const size_t stored_least = litryn_deflate_bytes(LITRYN_DEFLATE_STORE, 0);
    const size_t stored_full = litryn_deflate_bytes(LITRYN_DEFLATE_STORE, SIZE_MAX);
    printf("deflate bytes, least and full: compressed %zu/%zu, stored %zu/%zu\n", least, full,
           stored_least, stored_full);
    CHECK(stored_least <= 1024 && stored_full <= 65535 + 1024);
    CHECK(full > 300000 && least < 30000 && stored_least < least);
    size_t before = least;
    for (size_t n = 1; n <= 1u << 20; n = n * 2 + 1)
    {
        const size_t bytes = litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, n);
        CHECK(bytes >= before && bytes <= full && bytes <= least + 32 * n);
        CHECK(litryn_deflate_bytes(LITRYN_DEFLATE_STORE, n) <=
              stored_least + (n < 65535 ? 2 * n : 65535));
        before = bytes;
    }
    CHECK(litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, 16384) < full);
    CHECK(litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, 16385) == full);
    CHECK(litryn_deflate_bytes(LITRYN_DEFLATE_COMPRESS, 1000) < full / 8);
    litryn_deflate *d = made_for(LITRYN_DEFLATE_COMPRESS, 1000);
    CHECK(litryn_deflate_longest(d) == 1024);
    litryn_deflate_destroy(d);
    CHECK(litryn_deflate_longest(NULL) == 0);
}

/* The stored mode: 65,535 bytes a block, five header bytes each, the zlib frame; alike from a
 * state sized to the stream. */
static void stored(unsigned char *data, buffer *out, buffer *again)
{
    litryn_deflate *d = made(LITRYN_DEFLATE_STORE);
    const uint32_t frequency[] = {1, 1};
    unsigned char lengths[2] = {0};
    CHECK(litryn_deflate_test_lengths(d, frequency, 2, 2, lengths) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
    {
        const size_t n = sizes[s];
        make(3, data, n);
        reset(out);
        CHECK(pack(d, data, n, n > 4096 ? 4096 : n ? n : 1, out) == LITRYN_OK);
        CHECK(out->length == 2 + n + 5 * (n ? (n + 65534) / 65535 : 1) + 4);
        CHECK(out->data[0] == 0x78 && out->data[1] == 0x01);
        inflates_to(out, data, n);
        litryn_deflate *sized = made_for(LITRYN_DEFLATE_STORE, n);
        reset(again);
        CHECK(pack(sized, data, n, n > 1000 ? 1000 : n ? n : 1, again) == LITRYN_OK);
        CHECK(again->length == out->length && !memcmp(again->data, out->data, out->length));
        litryn_deflate_destroy(sized);
    }
    litryn_deflate_destroy(d);
}

/* The classic Huffman cost of these frequencies (two queues over sorted weights), unlimited; a
 * lone symbol still takes a one-bit code, as DEFLATE writes it. */
static uint64_t huffman_cost(const uint32_t *frequency, unsigned n)
{
    uint64_t leaves[300], merged[300];
    unsigned m = 0;
    for (unsigned s = 0; s < n; ++s)
    {
        if (frequency[s])
        {
            unsigned at = m++;
            while (at && leaves[at - 1] > frequency[s])
            {
                leaves[at] = leaves[at - 1];
                --at;
            }
            leaves[at] = frequency[s];
        }
    }
    uint64_t cost = m == 1 ? leaves[0] : 0;
    unsigned li = 0, mi = 0, mn = 0;
    for (unsigned k = 1; k < m; ++k)
    {
        uint64_t pair[2];
        for (unsigned j = 0; j < 2; ++j)
        {
            pair[j] = mi < mn && (li == m || merged[mi] < leaves[li]) ? merged[mi++] : leaves[li++];
        }
        merged[mn++] = pair[0] + pair[1];
        cost += pair[0] + pair[1];
    }
    return cost;
}

/* Lengths within their limit, a complete code (Kraft's sum exactly one), the optimal cost when the
 * limit does not bind, and Fibonacci weights (a code 29 deep unlimited) held to 15 and to 7. */
static void lengths(void)
{
    litryn_deflate *d = made(LITRYN_DEFLATE_COMPRESS);
    uint32_t frequency[286];
    unsigned char length[286];
    size_t checked = 0;
    for (unsigned round = 0; round < 3000; ++round)
    {
        const unsigned n = 2 + (unsigned)(next() % 285);
        const unsigned limit = round % 3 == 0 ? 7 + (unsigned)(next() % 9) : 15;
        if (n > 1u << limit)
        {
            continue;
        }
        const unsigned shape = round % 4;
        for (unsigned s = 0; s < n; ++s)
        {
            frequency[s] = shape == 0 ? (uint32_t)(next() % 1000)
                           : shape == 1
                               ? (s < 30 ? (s < 2 ? 1u : frequency[s - 1] + frequency[s - 2]) : 0u)
                           : shape == 2 ? (next() % 3 == 0 ? (uint32_t)(1u << (next() % 20)) : 0u)
                                        : (uint32_t)(next() % 2);
        }
        CHECK(litryn_deflate_test_lengths(d, frequency, n, limit, length) == LITRYN_OK);
        uint64_t kraft = 0, cost = 0;
        unsigned used = 0, deepest = 0;
        for (unsigned s = 0; s < n; ++s)
        {
            CHECK(length[s] <= limit && (!frequency[s] || length[s]));
            if (length[s])
            {
                kraft += UINT64_C(1) << (15 - length[s]);
                cost += (uint64_t)frequency[s] * length[s];
                deepest = length[s] > deepest ? length[s] : deepest;
                ++used;
            }
        }
        CHECK(used >= 2 && kraft == UINT64_C(1) << 15);
        const uint64_t best = huffman_cost(frequency, n);
        CHECK(cost >= best);
        if (shape == 1 && (n < 30 ? n : 30) - 1 > limit)
        {
            /* Fibonacci weights make a code as deep as their count less one, unlimited. */
            CHECK(deepest == limit);
        }
        ++checked;
    }
    CHECK(checked > 2000);
    /* Unlimited enough: package-merge is optimal, so it meets the classic cost exactly. */
    for (unsigned round = 0; round < 1000; ++round)
    {
        const unsigned n = 2 + (unsigned)(next() % 200);
        for (unsigned s = 0; s < n; ++s)
        {
            frequency[s] = (uint32_t)(next() % 50);
        }
        CHECK(litryn_deflate_test_lengths(d, frequency, n, 15, length) == LITRYN_OK);
        uint64_t cost = 0;
        for (unsigned s = 0; s < n; ++s)
        {
            cost += (uint64_t)frequency[s] * length[s];
        }
        CHECK(cost == huffman_cost(frequency, n));
    }
    CHECK(litryn_deflate_test_lengths(d, frequency, 287, 15, length) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_deflate_test_lengths(d, frequency, 19, 4, length) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_deflate_destroy(d);
}

/* What every platform and build makes of a fixed corpus, by its SHA-256: from one full state,
 * and from one kept as a writer keeps it (sized to the longest stream yet). */
static void pinned(unsigned char *data, buffer *out)
{
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        litryn_deflate *d = pass ? NULL : made(LITRYN_DEFLATE_COMPRESS);
        buffer all = {0};
        state = UINT64_C(0x9e3779b97f4a7c15);
        for (unsigned kind = 0; kind < KINDS; ++kind)
        {
            for (size_t n = 0; n <= 200000; n = n * 3 + 1)
            {
                make(kind, data, n);
                reset(out);
                d = pass ? grown(d, LITRYN_DEFLATE_COMPRESS, n) : d;
                CHECK(pack(d, data, n, 5000, out) == LITRYN_OK);
                CHECK(collect(&all, out->data, out->length) == LITRYN_OK);
            }
        }
        unsigned char digest[32];
        CHECK(litryn_resource_digest(all.data, all.length, digest) == LITRYN_OK);
        char hex[65];
        for (size_t i = 0; i < 32; ++i)
        {
            snprintf(hex + 2 * i, 3, "%02x", digest[i]);
        }
        printf("corpus (%s state): %zu bytes compressed, sha256 %s\n", pass ? "kept" : "full",
               all.length, hex);
        CHECK(!strcmp(hex, "040c8bb0e976557cbb154dfdb68ac4c7a61dc1346173fb2862d781f99832d220"));
        free(all.data);
        litryn_deflate_destroy(d);
    }
}

/* A failed sink at any of its calls abandons that stream alone; a failed allocation leaves
 * nothing. */
static void failures(unsigned char *data, buffer *out)
{
    const size_t n = 1000000;
    make(3, data, n);
    litryn_deflate *d = made(LITRYN_DEFLATE_COMPRESS);
    buffer reference = {0};
    CHECK(pack(d, data, n, 3000, &reference) == LITRYN_OK);
    const size_t calls = reference.calls;
    CHECK(calls > 2);
    for (size_t k = 1; k <= calls; ++k)
    {
        reset(out);
        out->fail_at = k;
        CHECK(pack(d, data, n, 3000, out) == LITRYN_ERROR_LIMIT);
        reset(out);
        CHECK(pack(d, data, n, 3000, out) == LITRYN_OK);
        CHECK(out->length == reference.length && !memcmp(out->data, reference.data, out->length));
    }
    litryn_deflate_destroy(d);
    free(reference.data);
    static const size_t longest[] = {0, 100, 16384, 16385, 40000, SIZE_MAX};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        for (size_t k = 0; k < sizeof(longest) / sizeof(longest[0]); ++k)
        {
            test_allocator_state memory = {0};
            memory.fail_on_attempt = 1;
            litryn_deflate *none = NULL;
            CHECK(litryn_deflate_create(test_allocator_make(&memory), (litryn_deflate_mode)mode,
                                        longest[k], &none) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(!none && memory.live_count == 0);
            memory.fail_on_attempt = 0;
            CHECK(litryn_deflate_create(test_allocator_make(&memory), (litryn_deflate_mode)mode,
                                        longest[k], &none) == LITRYN_OK);
            CHECK(memory.attempts == 2 && memory.live_count == 1 &&
                  test_allocator_live_bytes(&memory) ==
                      litryn_deflate_bytes((litryn_deflate_mode)mode, longest[k]));
            litryn_deflate_destroy(none);
            CHECK(memory.live_count == 0 && !memory.metadata_error);
        }
    }
    litryn_deflate *d2 = made(LITRYN_DEFLATE_COMPRESS);
    CHECK(litryn_deflate_create(litryn_allocator_system(), (litryn_deflate_mode)2, SIZE_MAX, &d) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_deflate_write(d2, NULL, 1, true, collect, out) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_deflate_write(d2, data, 1, true, NULL, out) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_deflate_test_position(d2, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    reset(out);
    CHECK(litryn_deflate_write(d2, data, 1, true, collect, out) == LITRYN_OK);
    CHECK(litryn_deflate_test_position(d2, 5) == LITRYN_ERROR_INVALID_ARGUMENT);
    litryn_deflate_destroy(d2);
    litryn_deflate_destroy(NULL);
}

/* Positions near the end of their range: the rebase changes nothing that is made. */
static void rebased(unsigned char *data, buffer *a, buffer *b)
{
    static const uint32_t starts[] = {UINT32_MAX - 4u * 32768 - 70000, UINT32_MAX - 4u * 32768};
    for (size_t s = 0; s < 2; ++s)
    {
        litryn_deflate *near = made(LITRYN_DEFLATE_COMPRESS);
        CHECK(litryn_deflate_test_position(near, starts[s]) == LITRYN_OK);
        litryn_deflate *fresh = made(LITRYN_DEFLATE_COMPRESS);
        for (unsigned stream = 0; stream < 4; ++stream)
        {
            const size_t n = stream == 2 ? 1500000 : 300000;
            make(stream == 2 ? 5 : stream, data, n);
            reset(a);
            reset(b);
            CHECK(pack(near, data, n, 4096, a) == LITRYN_OK);
            CHECK(pack(fresh, data, n, n, b) == LITRYN_OK);
            CHECK(a->length == b->length && !memcmp(a->data, b->data, a->length));
            inflates_to(a, data, n);
        }
        litryn_deflate_destroy(near);
        litryn_deflate_destroy(fresh);
    }
}

#if LITRYN_TEST_ZLIB
static double seconds(void)
{
    struct timespec t;
    CHECK(timespec_get(&t, TIME_UTC) == TIME_UTC);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static size_t zlib_level6(const unsigned char *in, size_t n, unsigned char *out, size_t cap)
{
    z_stream z = {.zalloc = zalloc, .zfree = zfree};
    CHECK(deflateInit2(&z, 6, Z_DEFLATED, 15, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    z.next_in = (Bytef *)(uintptr_t)in;
    z.avail_in = (uInt)n;
    z.next_out = out;
    z.avail_out = (uInt)cap;
    CHECK(deflate(&z, Z_FINISH) == Z_STREAM_END);
    const size_t written = z.total_out;
    CHECK(deflateEnd(&z) == Z_OK);
    return written;
}

/* Each file compressed by both, timed over enough repetitions; sizes and times printed. */
static int bench(int count, char **paths)
{
    litryn_deflate *d = made(LITRYN_DEFLATE_COMPRESS);
    buffer out = {0}, all = {0};
    size_t total = 0, ours = 0, theirs = 0;
    double ours_time = 0, theirs_time = 0;
    for (int f = 0; f < count; ++f)
    {
        FILE *file = fopen(paths[f], "rb");
        CHECK(file);
        CHECK(fseek(file, 0, SEEK_END) == 0);
        const long size = ftell(file);
        CHECK(size >= 0 && fseek(file, 0, SEEK_SET) == 0);
        const size_t n = (size_t)size;
        unsigned char *in = malloc(n ? n : 1);
        unsigned char *z = malloc(n + n / 100 + 1024);
        CHECK(in && z && fread(in, 1, n, file) == n);
        fclose(file);
        const unsigned repeat = n < 100000 ? 50 : n < 2000000 ? 5 : 1;
        litryn_deflate *sized = made_for(LITRYN_DEFLATE_COMPRESS, n);
        size_t mine = 0, zl = 0;
        double t0 = seconds();
        for (unsigned r = 0; r < repeat; ++r)
        {
            reset(&out);
            CHECK(pack(d, in, n, n ? n : 1, &out) == LITRYN_OK);
            mine = out.length;
        }
        double t1 = seconds();
        for (unsigned r = 0; r < repeat; ++r)
        {
            zl = zlib_level6(in, n, z, n + n / 100 + 1024);
        }
        double t2 = seconds();
        inflates_to(&out, in, n);
        buffer again = {0};
        CHECK(pack(sized, in, n, n ? n : 1, &again) == LITRYN_OK);
        CHECK(again.length == out.length && !memcmp(again.data, out.data, out.length));
        free(again.data);
        litryn_deflate_destroy(sized);
        CHECK(collect(&all, out.data, out.length) == LITRYN_OK);
        total += n;
        ours += mine;
        theirs += zl;
        ours_time += (t1 - t0) / repeat;
        theirs_time += (t2 - t1) / repeat;
        free(in);
        free(z);
    }
    unsigned char digest[32];
    CHECK(litryn_resource_digest(all.data, all.length, digest) == LITRYN_OK);
    printf("bench: %d files, %zu bytes: in-tree %zu bytes in %.3f s (%.1f MB/s), zlib 6 %zu "
           "bytes in %.3f s (%.1f MB/s), in-tree/zlib time %.3f; in-tree streams' sha256 ",
           count, total, ours, ours_time, (double)total / ours_time / 1e6, theirs, theirs_time,
           (double)total / theirs_time / 1e6, ours_time / theirs_time);
    for (size_t i = 0; i < 32; ++i)
    {
        printf("%02x", digest[i]);
    }
    putchar('\n');
    free(all.data);
    free(out.data);
    litryn_deflate_destroy(d);
    return 0;
}

/* Random inputs, sizes, splits and modes on one state, against fresh states and both inflaters. */
static int fuzz(unsigned char *data)
{
    litryn_deflate *used[2] = {made(LITRYN_DEFLATE_COMPRESS), made(LITRYN_DEFLATE_STORE)};
    litryn_deflate *kept[2] = {NULL, NULL};
    buffer a = {0}, b = {0};
    size_t rounds = 0;
    for (; rounds < 4000; ++rounds)
    {
        const unsigned kind = (unsigned)(next() % KINDS);
        const size_t n = (size_t)(next() % (rounds % 50 == 0 ? 600000 : 20000));
        const unsigned mode = next() % 8 == 0;
        make(kind, data, n);
        /* Mix kinds inside one stream too. */
        for (size_t k = 0; n && k < next() % 4; ++k)
        {
            const size_t at = (size_t)(next() % n);
            const size_t length = (size_t)(next() % (n - at + 1));
            make((unsigned)(next() % KINDS), data + at, length);
        }
        reset(&a);
        reset(&b);
        CHECK(pack(used[mode], data, n, 0, &a) == LITRYN_OK);
        litryn_deflate *fresh = made((litryn_deflate_mode)mode);
        CHECK(pack(fresh, data, n, n ? n : 1, &b) == LITRYN_OK);
        litryn_deflate_destroy(fresh);
        CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        /* Sized to the stream, fresh and kept as a writer keeps it. */
        litryn_deflate *sized = made_for((litryn_deflate_mode)mode, n);
        kept[mode] = grown(kept[mode], (litryn_deflate_mode)mode, n);
        litryn_deflate *const states[] = {sized, kept[mode]};
        for (size_t k = 0; k < 2; ++k)
        {
            reset(&b);
            CHECK(pack(states[k], data, n, 0, &b) == LITRYN_OK);
            CHECK(a.length == b.length && !memcmp(a.data, b.data, a.length));
        }
        litryn_deflate_destroy(sized);
        inflates_to(&a, data, n);
    }
    litryn_deflate_destroy(used[0]);
    litryn_deflate_destroy(used[1]);
    litryn_deflate_destroy(kept[0]);
    litryn_deflate_destroy(kept[1]);
    free(a.data);
    free(b.data);
    printf("PASS deflate fuzz: %zu random streams inflate exactly by core's inflater and zlib, "
           "alike however split and from states sized to them\n",
           rounds);
    return 0;
}
#endif

int main(int argc, char **argv)
{
    static unsigned char data[1500000];
#if LITRYN_TEST_ZLIB
    if (argc > 1 && !strcmp(argv[1], "fuzz"))
    {
        return fuzz(data);
    }
    if (argc > 1 && !strcmp(argv[1], "bench"))
    {
        return bench(argc - 2, argv + 2);
    }
#else
    (void)argc;
    (void)argv;
#endif
    buffer whole = {0}, split = {0};
    size_t streams = 0;
    litryn_deflate *used = made(LITRYN_DEFLATE_COMPRESS);
    round_trips(used, data, &whole, &split, &streams);
    lengths();
    proportional();
    litryn_deflate_destroy(used);
    stored(data, &whole, &split);
    failures(data, &whole);
    rebased(data, &whole, &split);
    pinned(data, &whole);
    free(whole.data);
    free(split.data);
    free(back);
    printf("PASS deflate: %zu streams inflate exactly, alike however split, on a used state and "
           "on states sized to them; memory in proportion, code lengths, stored blocks, failures, "
           "rebasing and the pinned corpus\n",
           streams);
    return 0;
}
