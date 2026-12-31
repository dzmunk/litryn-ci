#include "deflate.h"

#include <string.h>

/* ---- Deflate (RFC 1951) in a zlib stream (RFC 1950) -----------------------------------------
 * The window holds up to two windows of input; positions are counted in uint32_t from the state's
 * creation, so a hash head, or a chain's distance back, from an earlier stream leads to a position
 * older than the stream's start, and nothing is cleared between streams. A position is coded only
 * once LOOKAHEAD bytes follow it, or the stream ends, so no decision sees where a write stopped.
 * The matcher finds exactly the matches a byte-by-byte search of the same chains would (zlib's
 * level 6 rules); its speed comes from what it skips, never from what it decides.
 *
 * A state made for streams of at most SMALL bytes holds less and makes the same bytes: its window
 * holds the whole stream (so nothing slides), its chains are indexed by position modulo the
 * stream's capacity (no two of a stream's positions share an entry), and the heads are a map from
 * the same 15-bit hash to the stream's last position with it (an open-addressed table of twice the
 * capacity, emptied as each stream ends by rehashing that stream's bytes). Every match decision
 * reads the same chains and constants; only capacities shrink. A head left by an earlier stream,
 * which the full state keeps and the map does not, is never followed: it is below the stream's
 * start, the floor of every walk. */

enum
{
    WINDOW = 32768,
    WINDOW_MASK = WINDOW - 1,
    SLIDING_BYTES = 2 * WINDOW,
    MIN_MATCH = 3,
    MAX_MATCH = 258,
    LOOKAHEAD = MAX_MATCH + MIN_MATCH + 1,
    /* The farthest distance looked at: whatever slides, it is still in the window. */
    MAX_DISTANCE = WINDOW - LOOKAHEAD,
    HASH_BITS = 15,
    HASH_SIZE = 1 << HASH_BITS,
    TOKENS = 16384,
    /* A block is stored only when it spans at most this many bytes, which the window still holds
     * (a slide keeps more than WINDOW - LOOKAHEAD bytes before the next byte coded). */
    STORED_SPAN = WINDOW - 1024,
    OUT_BYTES = 16384,
    STORE_BLOCK = 65535,
    /* The largest capacity a sized state has (past it, the full state is smaller), the least, and
     * the output buffer of a stored state, which holds only block headers and the frame. */
    SMALL = 16384,
    LEAST = 64,
    STORE_OUT = 64,
    LITERALS = 286,
    FIXED_LITERALS = 288,
    DISTANCES = 30,
    CODE_LENGTHS = 19,
    /* zlib's level 6 settings: chains of 128, good 8, lazy 16, nice 128, a three-byte match
     * farther than 4096 not worth its distance. */
    CHAIN = 128,
    GOOD = 8,
    LAZY = 16,
    NICE = 128,
    TOO_FAR = 4096
};

/* Rebase every position when the window's base passes this (litryn_deflate_test_position). */
#define REBASE_AT (UINT32_MAX - 4u * WINDOW)

typedef struct huffman_tables
{
    uint32_t literal_frequency[LITERALS];
    uint32_t distance_frequency[DISTANCES];
    /* Codes of lengths and distances, made once at creation. */
    unsigned char length_code[256];
    unsigned char distance_code[512];
    /* Package-merge's lists: weights of two levels, and which items are packages at each. */
    uint64_t weight[2][2 * LITERALS];
    unsigned char package[15][2 * LITERALS];
    uint16_t order[LITERALS];
    /* A dynamic block's code-length sequence: symbol and extra bits. */
    unsigned char lengths_symbol[LITERALS + DISTANCES];
    unsigned char lengths_extra[LITERALS + DISTANCES];
} huffman_tables;

struct litryn_deflate
{
    litryn_allocator allocator;
    litryn_deflate_mode mode;
    litryn_deflate_sink sink;
    void *context;
    litryn_result failure;
    bool started, written;
    uint32_t adler_a, adler_b;
    uint64_t bits;
    unsigned bit_count;
    size_t out_fill;
    /* The window: `have` bytes from position `base`; `at` the next to code. */
    uint32_t base, start;
    size_t have, at;
    /* The block: the position of its first byte and of the byte after its last token. */
    uint32_t block, coded;
    unsigned match_length;
    uint32_t match_start;
    bool pending; /* The byte before `at` waits to be a literal or to start a match. */
    size_t token_count;
    huffman_tables *codes; /* Only a compressor codes symbols. */
    /* The longest stream it takes (SIZE_MAX: any), what it holds, and its parts, which follow it
     * in its one allocation. */
    size_t longest, bytes;
    size_t window_size, out_size;
    uint32_t chain_mask; /* WINDOW_MASK, or a sized state's capacity less one. */
    uint32_t map_mask;   /* A sized state's map's slots less one; zero when `head` is direct. */
    /* HASH_SIZE heads, or a sized state's map: slots of a hash << 16 and one more than its last
     * position's index in the window, zero when empty. */
    uint32_t *head;
    /* Each position's distance back to the one before it in its chain, at the position modulo
     * chain_mask + 1; 0 when there is none within reach. */
    uint16_t *chain;
    uint16_t *token_distance;   /* 0: a literal. */
    unsigned char *token_value; /* A literal, or a match's length less three. */
    unsigned char *out;
    unsigned char *window;
};

/* A state's parts for streams of at most `longest` bytes, in entries, and its bytes in all. */
typedef struct layout
{
    size_t longest, codes, heads, chain, tokens, out, window, bytes;
    uint32_t chain_mask, map_mask;
} layout;

static layout plan(litryn_deflate_mode mode, size_t longest)
{
    size_t c = LEAST;
    while (c < longest && c <= STORE_BLOCK)
    {
        c *= 2;
    }
    layout l = {0};
    if (mode == LITRYN_DEFLATE_STORE)
    {
        /* A stream that fits one stored block is one block either way. */
        l.longest = c < STORE_BLOCK ? c : SIZE_MAX;
        l.window = c < STORE_BLOCK ? c : STORE_BLOCK;
        l.out = STORE_OUT;
    }
    else if (c <= SMALL)
    {
        l.longest = c;
        l.heads = 2 * c;
        l.map_mask = (uint32_t)(2 * c - 1);
        l.chain = c;
        l.chain_mask = (uint32_t)(c - 1);
        l.tokens = c < TOKENS ? c : TOKENS; /* A token codes a byte at least. */
        l.out = c < OUT_BYTES ? c : OUT_BYTES;
        l.window = c;
    }
    else
    {
        l.longest = SIZE_MAX;
        l.heads = HASH_SIZE;
        l.chain = WINDOW;
        l.chain_mask = WINDOW_MASK;
        l.tokens = TOKENS;
        l.out = OUT_BYTES;
        l.window = SLIDING_BYTES;
    }
    l.codes = mode == LITRYN_DEFLATE_COMPRESS ? sizeof(huffman_tables) : 0;
    l.bytes = sizeof(litryn_deflate) + l.codes + l.heads * sizeof(uint32_t) +
              (l.chain + l.tokens) * sizeof(uint16_t) + l.tokens + l.out + l.window;
    return l;
}

/* Base lengths and extra bits of length codes 257 to 285, and of distance codes 0 to 29. */
static const uint16_t length_base[29] = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                         15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                         67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char length_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t distance_base[30] = {
    1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const unsigned char distance_extra[30] = {0, 0, 0,  0,  1,  1,  2,  2,  3,  3,
                                                 4, 4, 5,  5,  6,  6,  7,  7,  8,  8,
                                                 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
/* The order code-length code lengths are sent in. */
static const unsigned char length_order[CODE_LENGTHS] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                         11, 4,  12, 3, 13, 2, 14, 1, 15};

size_t litryn_deflate_bytes(litryn_deflate_mode mode, size_t longest)
{
    return plan(mode, longest).bytes;
}

size_t litryn_deflate_longest(const litryn_deflate *d)
{
    return d ? d->longest : 0;
}

static unsigned distance_symbol(const huffman_tables *codes, unsigned distance)
{
    const unsigned x = distance - 1;
    return x < 256 ? codes->distance_code[x] : codes->distance_code[256 + (x >> 7)];
}

/* ---- Output ---- */

static void out_flush(litryn_deflate *d)
{
    if (d->out_fill && d->failure == LITRYN_OK)
    {
        d->failure = d->sink(d->context, d->out, d->out_fill);
    }
    d->out_fill = 0;
}

static void out_byte(litryn_deflate *d, unsigned char byte)
{
    if (d->out_fill == d->out_size)
    {
        out_flush(d);
    }
    d->out[d->out_fill++] = byte;
}

/* Bits are sent from the least significant, at most 32 at a time; fewer than 32 wait in `bits`,
 * whole bytes among them too, so a byte count of them is what is sent. */
static void put_bits(litryn_deflate *d, uint32_t value, unsigned count)
{
    d->bits |= (uint64_t)value << d->bit_count;
    d->bit_count += count;
    if (d->bit_count >= 32)
    {
        if (d->out_fill + 4 > d->out_size)
        {
            out_flush(d);
        }
        unsigned char *at = d->out + d->out_fill;
        at[0] = (unsigned char)d->bits;
        at[1] = (unsigned char)(d->bits >> 8);
        at[2] = (unsigned char)(d->bits >> 16);
        at[3] = (unsigned char)(d->bits >> 24);
        d->out_fill += 4;
        d->bits >>= 32;
        d->bit_count -= 32;
    }
}

static void align_byte(litryn_deflate *d)
{
    while (d->bit_count >= 8)
    {
        out_byte(d, (unsigned char)d->bits);
        d->bits >>= 8;
        d->bit_count -= 8;
    }
    if (d->bit_count)
    {
        out_byte(d, (unsigned char)d->bits);
    }
    d->bits = 0;
    d->bit_count = 0;
}

/* ---- Huffman codes ---- */

/* Optimal lengths of at most `limit` bits for the symbols of freq[0, n) that occur (package-merge,
 * Larmore and Hirschberg), zero for the rest. Fewer than two occurring symbols get two of length
 * one (the lowest unused added), so every code is complete. Ties go to the lower symbol, and to a
 * leaf before a package, so equal frequencies give equal lengths everywhere. */
static void code_lengths(huffman_tables *codes, const uint32_t *freq, unsigned n, unsigned limit,
                         unsigned char *length)
{
    unsigned m = 0;
    for (unsigned s = 0; s < n; ++s)
    {
        length[s] = 0;
        if (freq[s])
        {
            /* Insertion by frequency, after equal ones: symbol order among ties. */
            unsigned at = m++;
            while (at && freq[codes->order[at - 1]] > freq[s])
            {
                codes->order[at] = codes->order[at - 1];
                --at;
            }
            codes->order[at] = (uint16_t)s;
        }
    }
    if (m < 2)
    {
        unsigned used = m ? codes->order[0] : n;
        for (unsigned s = 0, added = m; added < 2; ++s)
        {
            if (s != used)
            {
                length[s] = 1;
                ++added;
            }
        }
        if (m)
        {
            length[used] = 1;
        }
        return;
    }
    uint64_t *previous = codes->weight[0];
    uint64_t *current = codes->weight[1];
    for (unsigned i = 0; i < m; ++i)
    {
        previous[i] = freq[codes->order[i]];
        codes->package[0][i] = 0;
    }
    unsigned listed = m;
    for (unsigned level = 1; level < limit; ++level)
    {
        const unsigned packages = listed / 2;
        unsigned leaf = 0;
        size_t pack = 0;
        unsigned c = 0;
        while (leaf < m || pack < packages)
        {
            const uint64_t pair =
                pack < packages ? previous[2 * pack] + previous[2 * pack + 1] : UINT64_MAX;
            if (leaf < m && freq[codes->order[leaf]] <= pair)
            {
                current[c] = freq[codes->order[leaf++]];
                codes->package[level][c++] = 0;
            }
            else
            {
                current[c] = pair;
                codes->package[level][c++] = 1;
                ++pack;
            }
        }
        uint64_t *swap = previous;
        previous = current;
        current = swap;
        listed = c;
    }
    /* The first 2m - 2 items of the last list; each package there selects two items below. */
    unsigned take = 2 * m - 2;
    for (unsigned level = limit; level-- > 0;)
    {
        unsigned leaves = 0;
        unsigned packs = 0;
        for (unsigned i = 0; i < take; ++i)
        {
            if (codes->package[level][i])
            {
                ++packs;
            }
            else
            {
                ++leaves;
            }
        }
        for (unsigned i = 0; i < leaves; ++i)
        {
            ++length[codes->order[i]];
        }
        take = 2 * packs;
    }
}

static uint16_t reverse_bits(unsigned code, unsigned count)
{
    unsigned reversed = 0;
    for (unsigned i = 0; i < count; ++i)
    {
        reversed = reversed << 1 | (code & 1u);
        code >>= 1;
    }
    return (uint16_t)reversed;
}

/* Canonical codes (RFC 1951 3.2.2), bit-reversed for sending from the least significant bit. */
static void canonical_codes(const unsigned char *length, unsigned n, uint16_t *code)
{
    unsigned count[16] = {0};
    for (unsigned s = 0; s < n; ++s)
    {
        ++count[length[s]];
    }
    count[0] = 0;
    unsigned next[16] = {0};
    unsigned c = 0;
    for (unsigned bits = 1; bits < 16; ++bits)
    {
        c = (c + count[bits - 1]) << 1;
        next[bits] = c;
    }
    for (unsigned s = 0; s < n; ++s)
    {
        code[s] = length[s] ? reverse_bits(next[length[s]]++, length[s]) : 0;
    }
}

/* The fixed codes (RFC 1951 3.2.6), over all 288 literal/length symbols as their codes are
 * assigned, though 286 and 287 never occur. */
static void fixed_lengths(unsigned char *literal, unsigned char *distance)
{
    for (unsigned s = 0; s < FIXED_LITERALS; ++s)
    {
        literal[s] = s < 144 ? 8 : s < 256 ? 9 : s < 280 ? 7 : 8;
    }
    for (unsigned s = 0; s < DISTANCES; ++s)
    {
        distance[s] = 5;
    }
}

/* The block's symbols' bits under these lengths, extra bits included. */
static uint64_t data_bits(const huffman_tables *codes, const unsigned char *literal,
                          const unsigned char *distance)
{
    uint64_t bits = 0;
    for (unsigned s = 0; s < LITERALS; ++s)
    {
        bits += (uint64_t)codes->literal_frequency[s] *
                (literal[s] + (s > 256 ? length_extra[s - 257] : 0u));
    }
    for (unsigned s = 0; s < DISTANCES; ++s)
    {
        bits += (uint64_t)codes->distance_frequency[s] * (distance[s] + distance_extra[s]);
    }
    return bits;
}

/* The run-length coded sequence of `n` code lengths (RFC 1951 3.2.7) appended at *count. */
static void length_runs(huffman_tables *codes, const unsigned char *length, unsigned n,
                        unsigned *count)
{
    for (unsigned i = 0; i < n;)
    {
        const unsigned value = length[i];
        unsigned run = 1;
        while (i + run < n && length[i + run] == value)
        {
            ++run;
        }
        i += run;
        if (value == 0)
        {
            while (run >= 11)
            {
                const unsigned take = run < 138 ? run : 138;
                codes->lengths_symbol[*count] = 18;
                codes->lengths_extra[(*count)++] = (unsigned char)(take - 11);
                run -= take;
            }
            if (run >= 3)
            {
                codes->lengths_symbol[*count] = 17;
                codes->lengths_extra[(*count)++] = (unsigned char)(run - 3);
                run = 0;
            }
        }
        else
        {
            codes->lengths_symbol[*count] = (unsigned char)value;
            codes->lengths_extra[(*count)++] = 0;
            --run;
            while (run >= 3)
            {
                const unsigned take = run < 6 ? run : 6;
                codes->lengths_symbol[*count] = 16;
                codes->lengths_extra[(*count)++] = (unsigned char)(take - 3);
                run -= take;
            }
        }
        while (run--)
        {
            codes->lengths_symbol[*count] = (unsigned char)value;
            codes->lengths_extra[(*count)++] = 0;
        }
    }
}

static void send_tokens(litryn_deflate *d, const uint16_t *literal_code,
                        const unsigned char *literal_length, const uint16_t *distance_code,
                        const unsigned char *distance_length)
{
    for (size_t t = 0; t < d->token_count; ++t)
    {
        const unsigned value = d->token_value[t];
        const unsigned distance = d->token_distance[t];
        if (!distance)
        {
            put_bits(d, literal_code[value], literal_length[value]);
            continue;
        }
        const unsigned l = d->codes->length_code[value];
        put_bits(d, literal_code[257 + l], literal_length[257 + l]);
        if (length_extra[l])
        {
            put_bits(d, value + 3u - length_base[l], length_extra[l]);
        }
        const unsigned s = distance_symbol(d->codes, distance);
        put_bits(d, distance_code[s], distance_length[s]);
        if (distance_extra[s])
        {
            put_bits(d, distance - distance_base[s], distance_extra[s]);
        }
    }
    put_bits(d, literal_code[256], literal_length[256]);
}

/* Codes the block's tokens as the smallest of a stored, a fixed and a dynamic block. */
static void flush_block(litryn_deflate *d, bool last)
{
    huffman_tables *codes = d->codes;
    codes->literal_frequency[256] = 1;
    unsigned char literal_length[LITERALS];
    unsigned char distance_length[DISTANCES];
    unsigned char lengths_length[CODE_LENGTHS];
    uint16_t literal_code[FIXED_LITERALS];
    uint16_t distance_code[DISTANCES];
    uint16_t lengths_code[CODE_LENGTHS];
    code_lengths(codes, codes->literal_frequency, LITERALS, 15, literal_length);
    code_lengths(codes, codes->distance_frequency, DISTANCES, 15, distance_length);
    unsigned literals = LITERALS;
    unsigned distances = DISTANCES;
    while (literals > 257 && !literal_length[literals - 1])
    {
        --literals;
    }
    while (distances > 1 && !distance_length[distances - 1])
    {
        --distances;
    }
    unsigned sequence = 0;
    length_runs(codes, literal_length, literals, &sequence);
    length_runs(codes, distance_length, distances, &sequence);
    uint32_t lengths_frequency[CODE_LENGTHS] = {0};
    for (unsigned i = 0; i < sequence; ++i)
    {
        ++lengths_frequency[codes->lengths_symbol[i]];
    }
    code_lengths(codes, lengths_frequency, CODE_LENGTHS, 7, lengths_length);
    unsigned code_count = CODE_LENGTHS;
    while (code_count > 4 && !lengths_length[length_order[code_count - 1]])
    {
        --code_count;
    }
    uint64_t dynamic = 3 + 5 + 5 + 4 + 3 * (uint64_t)code_count;
    for (unsigned i = 0; i < sequence; ++i)
    {
        const unsigned s = codes->lengths_symbol[i];
        dynamic += lengths_length[s] + (s == 16 ? 2u : s == 17 ? 3u : s == 18 ? 7u : 0u);
    }
    dynamic += data_bits(codes, literal_length, distance_length);
    unsigned char fixed_literal[FIXED_LITERALS];
    unsigned char fixed_distance[DISTANCES];
    fixed_lengths(fixed_literal, fixed_distance);
    const uint64_t fixed = 3 + data_bits(codes, fixed_literal, fixed_distance);
    const uint32_t span = d->coded - d->block;
    const bool storable = span <= STORED_SPAN;
    const uint64_t stored = 3 + (8 - (d->bit_count + 3) % 8) % 8 + 32 + 8 * (uint64_t)span;
    if (storable && stored < fixed && stored < dynamic)
    {
        put_bits(d, last ? 1u : 0u, 3);
        align_byte(d);
        out_byte(d, (unsigned char)(span & 0xff));
        out_byte(d, (unsigned char)(span >> 8));
        out_byte(d, (unsigned char)(~span & 0xff));
        out_byte(d, (unsigned char)((~span >> 8) & 0xff));
        out_flush(d);
        if (span && d->failure == LITRYN_OK)
        {
            d->failure = d->sink(d->context, d->window + (uint32_t)(d->block - d->base), span);
        }
    }
    else if (fixed <= dynamic)
    {
        put_bits(d, (last ? 1u : 0u) | 1u << 1, 3);
        canonical_codes(fixed_literal, FIXED_LITERALS, literal_code);
        canonical_codes(fixed_distance, DISTANCES, distance_code);
        send_tokens(d, literal_code, fixed_literal, distance_code, fixed_distance);
    }
    else
    {
        put_bits(d, (last ? 1u : 0u) | 2u << 1, 3);
        put_bits(d, literals - 257, 5);
        put_bits(d, distances - 1, 5);
        put_bits(d, code_count - 4, 4);
        for (unsigned i = 0; i < code_count; ++i)
        {
            put_bits(d, lengths_length[length_order[i]], 3);
        }
        canonical_codes(lengths_length, CODE_LENGTHS, lengths_code);
        for (unsigned i = 0; i < sequence; ++i)
        {
            const unsigned s = codes->lengths_symbol[i];
            put_bits(d, lengths_code[s], lengths_length[s]);
            if (s >= 16)
            {
                put_bits(d, codes->lengths_extra[i], s == 16 ? 2u : s == 17 ? 3u : 7u);
            }
        }
        canonical_codes(literal_length, LITERALS, literal_code);
        canonical_codes(distance_length, DISTANCES, distance_code);
        send_tokens(d, literal_code, literal_length, distance_code, distance_length);
    }
    d->token_count = 0;
    memset(codes->literal_frequency, 0, sizeof(codes->literal_frequency));
    memset(codes->distance_frequency, 0, sizeof(codes->distance_frequency));
    d->block = d->coded;
}

/* ---- Matching ---- */

static uint32_t hash3(const unsigned char *p)
{
    const uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return (v * UINT32_C(2654435761)) >> (32 - HASH_BITS);
}

/* Enters the three bytes at window index `at` in their chain; returns the chain's last entry. A
 * distance of a window or more is never followed (MAX_DISTANCE), so it is kept as none. */
static uint32_t chain_entry(litryn_deflate *d, uint32_t position, uint32_t previous)
{
    const uint32_t distance = position - previous;
    d->chain[position & d->chain_mask] = (uint16_t)(distance < WINDOW ? distance : 0);
    return previous;
}

static uint32_t insert(litryn_deflate *d, size_t at)
{
    const uint32_t h = hash3(d->window + at);
    const uint32_t position = d->base + (uint32_t)at;
    const uint32_t previous = d->head[h];
    d->head[h] = position;
    return chain_entry(d, position, previous);
}

/* The same for a sized state, whose heads are its map: the window holds the whole stream from
 * `base`, so an index is a position. */
static uint32_t insert_mapped(litryn_deflate *d, size_t at)
{
    const uint32_t h = hash3(d->window + at);
    uint32_t slot = h & d->map_mask;
    while (d->head[slot] && d->head[slot] >> 16 != h)
    {
        slot = (slot + 1) & d->map_mask;
    }
    const uint32_t previous = d->head[slot] ? d->base + (d->head[slot] & 0xffffu) - 1 : 0;
    d->head[slot] = h << 16 | (uint32_t)(at + 1);
    return chain_entry(d, d->base + (uint32_t)at, previous);
}

/* Empties a sized state's map of the stream in its window: every slot the stream filled lies in
 * a run of filled slots from the home of one of its hashes, and is emptied by the first walk from
 * a home before it in that run (no slot was emptied while the stream was written). */
static void map_clear(litryn_deflate *d)
{
    for (size_t at = 0; at + MIN_MATCH <= d->have; ++at)
    {
        uint32_t slot = hash3(d->window + at) & d->map_mask;
        while (d->head[slot])
        {
            d->head[slot] = 0;
            slot = (slot + 1) & d->map_mask;
        }
    }
}

static uint64_t load64(const unsigned char *p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint16_t load16(const unsigned char *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* How far a[0, most) and b[0, most) agree from `length`, eight bytes compared at a time. */
static unsigned agree(const unsigned char *a, const unsigned char *b, unsigned length,
                      unsigned most)
{
    while (length + 8 <= most && load64(a + length) == load64(b + length))
    {
        length += 8;
    }
    while (length < most && a[length] == b[length])
    {
        ++length;
    }
    return length;
}

/* The caller gives the first candidate in reach, at or above floor and before the current byte.
 * Walk back to floor for the longest match longer than the previous one and set match_start
 * when one is found. A candidate can be longer than `best` only if
 * it agrees with `here` at 0, 1, best - 1 and best (best is at least 2), so those are looked at
 * first; the walk ends when nothing longer can be found. */
static unsigned longest_match(litryn_deflate *d, uint32_t candidate, uint32_t floor,
                              size_t available)
{
    const unsigned char *const window = d->window;
    const uint16_t *const chain = d->chain;
    const uint32_t chain_mask = d->chain_mask;
    const uint32_t base = d->base;
    const unsigned char *const here = window + d->at;
    const unsigned most = available < MAX_MATCH ? (unsigned)available : MAX_MATCH;
    const unsigned nice = most < NICE ? most : NICE;
    unsigned best = d->match_length;
    uint32_t start = d->match_start;
    unsigned left = best >= GOOD ? CHAIN / 4 : CHAIN;
    if (best >= most)
    {
        return best;
    }
    const uint16_t head = load16(here);
    uint16_t end = load16(here + best - 1);
    do
    {
        const unsigned char *there = window + (uint32_t)(candidate - base);
        if (load16(there + best - 1) == end && load16(there) == head)
        {
            const unsigned length = agree(there, here, 2, most);
            if (length > best)
            {
                best = length;
                start = candidate;
                if (length >= nice)
                {
                    break;
                }
                end = load16(here + best - 1);
            }
        }
        const uint32_t back = chain[candidate & chain_mask];
        if (!back || back > candidate - floor)
        {
            break;
        }
        candidate -= back;
    } while (--left);
    d->match_start = start;
    return best;
}

static void emit_literal(litryn_deflate *d, unsigned char byte)
{
    d->token_value[d->token_count] = byte;
    d->token_distance[d->token_count++] = 0;
    ++d->codes->literal_frequency[byte];
    ++d->coded;
}

static void emit_match(litryn_deflate *d, unsigned length, unsigned distance)
{
    d->token_value[d->token_count] = (unsigned char)(length - MIN_MATCH);
    d->token_distance[d->token_count++] = (uint16_t)distance;
    ++d->codes->literal_frequency[257 + d->codes->length_code[length - MIN_MATCH]];
    ++d->codes->distance_frequency[distance_symbol(d->codes, distance)];
    d->coded += length;
}

/* Codes every position LOOKAHEAD bytes from the window's end, or every one when `last`. */
static void compress_with(litryn_deflate *d, bool last, bool mapped)
{
    while (d->failure == LITRYN_OK)
    {
        const size_t available = d->have - d->at;
        if (!available || (!last && available < LOOKAHEAD))
        {
            break;
        }
        const uint32_t position = d->base + (uint32_t)d->at;
        const uint32_t reach =
            position - d->start > MAX_DISTANCE ? position - MAX_DISTANCE : d->start;
        const uint32_t head =
            available >= MIN_MATCH ? (mapped ? insert_mapped(d, d->at) : insert(d, d->at)) : 0;
        const unsigned previous_length = d->match_length;
        const uint32_t previous_match = d->match_start;
        unsigned length = MIN_MATCH - 1;
        if (head >= reach && head < position && previous_length < LAZY)
        {
            length = longest_match(d, head, reach, available);
            if (length == MIN_MATCH && position - d->match_start > TOO_FAR)
            {
                length = MIN_MATCH - 1;
            }
        }
        if (previous_length >= MIN_MATCH && length <= previous_length)
        {
            emit_match(d, previous_length, position - 1 - previous_match);
            /* The match started one byte ago. Index its remaining positions with at least
             * MIN_MATCH bytes in the window, including any bytes beyond the match. */
            const size_t after = d->at + previous_length - 1;
            const size_t past = d->have - (MIN_MATCH - 1);
            const size_t end = after < past ? after : past;
            for (size_t i = d->at + 1; i < end; ++i)
            {
                (void)(mapped ? insert_mapped(d, i) : insert(d, i));
            }
            d->at = after;
            d->pending = false;
            d->match_length = MIN_MATCH - 1;
        }
        else
        {
            if (d->pending)
            {
                emit_literal(d, d->window[d->at - 1]);
            }
            d->match_length = length;
            d->pending = true;
            ++d->at;
        }
        if (d->token_count == TOKENS)
        {
            flush_block(d, false);
        }
    }
    if (last && d->failure == LITRYN_OK)
    {
        if (d->pending)
        {
            emit_literal(d, d->window[d->at - 1]);
            d->pending = false;
        }
        flush_block(d, true);
    }
}

/* A full state's loop and a sized state's, each with its own heads (the test hoisted out). */
static void compress(litryn_deflate *d, bool last)
{
    if (d->map_mask)
    {
        compress_with(d, last, true);
    }
    else
    {
        compress_with(d, last, false);
    }
}

/* Moves every position down by a multiple of the window (so each keeps its chain entry, found at
 * its position modulo the window, a distance that does not change), leaving the window's base at
 * most WINDOW; a head then at or below zero was older than the stream's start or out of reach,
 * and is dropped. A chain stops before subtracting a distance that would cross its floor. */
static void rebase(litryn_deflate *d)
{
    const uint32_t delta = (d->base - 1) & ~(uint32_t)WINDOW_MASK;
    for (size_t i = 0; !d->map_mask && i < HASH_SIZE; ++i) /* A map holds indexes. */
    {
        d->head[i] = d->head[i] > delta ? d->head[i] - delta : 0;
    }
    d->base -= delta;
    d->start = d->start > delta ? d->start - delta : 1;
    d->block -= delta;
    d->coded -= delta;
    d->match_start -= delta;
}

static void advance_base(litryn_deflate *d, uint32_t amount)
{
    if (d->base > REBASE_AT - amount)
    {
        rebase(d);
    }
    d->base += amount;
}

static void begin_stream(litryn_deflate *d)
{
    d->started = false;
    d->adler_a = 1;
    d->adler_b = 0;
    d->bits = 0;
    d->bit_count = 0;
    d->out_fill = 0;
    if (d->mode == LITRYN_DEFLATE_COMPRESS)
    {
        if (d->map_mask)
        {
            map_clear(d);
        }
        advance_base(d, (uint32_t)d->have);
        d->start = d->base;
        d->block = d->coded = d->base;
        d->match_length = MIN_MATCH - 1;
        d->match_start = d->base;
        d->pending = false;
        d->token_count = 0;
        memset(d->codes->literal_frequency, 0, sizeof(d->codes->literal_frequency));
        memset(d->codes->distance_frequency, 0, sizeof(d->codes->distance_frequency));
    }
    d->have = 0;
    d->at = 0;
}

static void initialize_codes(huffman_tables *codes)
{
    for (unsigned l = 0; l < 29; ++l)
    {
        const unsigned end = l + 1 < 29 ? length_base[l + 1] : 259;
        for (unsigned length = length_base[l]; length < end && length <= MAX_MATCH; ++length)
        {
            codes->length_code[length - MIN_MATCH] = (unsigned char)l;
        }
    }
    /* Each code's distances less one: the first 256 one entry each, the rest one entry for each
     * 128, which no code past the first 256 divides (its bases less one are multiples of 128). */
    for (unsigned s = 0; s < DISTANCES; ++s)
    {
        const unsigned end = (s + 1 < DISTANCES ? distance_base[s + 1] : 32769) - 1;
        for (unsigned x = distance_base[s] - 1u; x < end; x += x < 256 ? 1 : 128)
        {
            codes->distance_code[x < 256 ? x : 256 + (x >> 7)] = (unsigned char)s;
        }
    }
}

litryn_result litryn_deflate_create(litryn_allocator allocator, litryn_deflate_mode mode,
                                    size_t longest, litryn_deflate **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) ||
        (mode != LITRYN_DEFLATE_COMPRESS && mode != LITRYN_DEFLATE_STORE))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const layout parts = plan(mode, longest);
    litryn_deflate *d = NULL;
    const litryn_result r =
        litryn_allocate(allocator, parts.bytes, _Alignof(litryn_deflate), (void **)&d);
    if (r != LITRYN_OK)
    {
        return r;
    }
    memset(d, 0, sizeof(*d) + parts.codes);
    /* Widest parts first, so each is aligned after the state. */
    _Static_assert(_Alignof(litryn_deflate) >= _Alignof(huffman_tables),
                   "compressor table alignment");
    unsigned char *part = (unsigned char *)(d + 1);
    if (parts.codes)
    {
        d->codes = (huffman_tables *)(void *)part;
        part += parts.codes;
        initialize_codes(d->codes);
    }
    d->head = (uint32_t *)(void *)part;
    part += parts.heads * sizeof(uint32_t);
    d->chain = (uint16_t *)(void *)part;
    part += parts.chain * sizeof(uint16_t);
    d->token_distance = (uint16_t *)(void *)part;
    part += parts.tokens * sizeof(uint16_t);
    d->token_value = part;
    part += parts.tokens;
    d->out = part;
    part += parts.out;
    d->window = part;
    memset(d->head, 0, parts.heads * sizeof(uint32_t));
    memset(d->chain, 0, parts.chain * sizeof(uint16_t));
    d->longest = parts.longest;
    d->bytes = parts.bytes;
    d->window_size = parts.window;
    d->out_size = parts.out;
    d->chain_mask = parts.chain_mask;
    d->map_mask = parts.map_mask;
    d->allocator = allocator;
    d->mode = mode;
    d->base = 1;
    begin_stream(d);
    *out = d;
    return LITRYN_OK;
}

litryn_result litryn_deflate_test_position(litryn_deflate *d, uint32_t position)
{
    if (!d || d->written || !position || position > REBASE_AT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    d->base = position;
    begin_stream(d);
    return LITRYN_OK;
}

litryn_result litryn_deflate_test_lengths(litryn_deflate *d, const uint32_t *frequency, unsigned n,
                                          unsigned limit, unsigned char *length)
{
    if (!d || d->mode != LITRYN_DEFLATE_COMPRESS || !frequency || !length || n < 2 ||
        n > LITERALS || limit < 2 || limit > 15 || (n > 1u << limit))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    code_lengths(d->codes, frequency, n, limit, length);
    return LITRYN_OK;
}

static void adler(litryn_deflate *d, const unsigned char *bytes, size_t count)
{
    uint32_t a = d->adler_a;
    uint32_t b = d->adler_b;
    while (count)
    {
        /* 5552 bytes keep b below 2^32 before it is reduced (zlib's NMAX). */
        size_t take = count < 5552 ? count : 5552;
        count -= take;
        for (; take >= 8; take -= 8, bytes += 8)
        {
            a += bytes[0];
            b += a;
            a += bytes[1];
            b += a;
            a += bytes[2];
            b += a;
            a += bytes[3];
            b += a;
            a += bytes[4];
            b += a;
            a += bytes[5];
            b += a;
            a += bytes[6];
            b += a;
            a += bytes[7];
            b += a;
        }
        while (take--)
        {
            a += *bytes++;
            b += a;
        }
        a %= 65521u;
        b %= 65521u;
    }
    d->adler_a = a;
    d->adler_b = b;
}

static void store_block(litryn_deflate *d, bool last)
{
    const unsigned length = (unsigned)d->have;
    out_byte(d, last ? 1 : 0);
    out_byte(d, (unsigned char)(length & 0xff));
    out_byte(d, (unsigned char)(length >> 8));
    out_byte(d, (unsigned char)(~length & 0xff));
    out_byte(d, (unsigned char)((~length >> 8) & 0xff));
    out_flush(d);
    if (length && d->failure == LITRYN_OK)
    {
        d->failure = d->sink(d->context, d->window, length);
    }
    d->have = 0;
}

litryn_result litryn_deflate_write(litryn_deflate *d, const unsigned char *bytes, size_t count,
                                   bool last, litryn_deflate_sink sink, void *context)
{
    if (!d || !sink || (!bytes && count))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > d->window_size - d->have && d->longest != SIZE_MAX)
    {
        /* Longer than the state was made for: the stream is abandoned. */
        begin_stream(d);
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    d->sink = sink;
    d->context = context;
    d->failure = LITRYN_OK;
    d->written = true;
    if (!d->started)
    {
        /* CMF 0x78: deflate with a 32 KiB window. FLG: 0x01 says the fastest (stored), 0x9c the
         * default; neither has a dictionary, and each makes the header a multiple of 31. */
        out_byte(d, 0x78);
        out_byte(d, d->mode == LITRYN_DEFLATE_STORE ? 0x01 : 0x9c);
        d->started = true;
    }
    adler(d, bytes, count);
    if (d->mode == LITRYN_DEFLATE_STORE)
    {
        while (count && d->failure == LITRYN_OK)
        {
            if (d->have == STORE_BLOCK)
            {
                store_block(d, false);
            }
            const size_t room = STORE_BLOCK - d->have;
            const size_t take = count < room ? count : room;
            memcpy(d->window + d->have, bytes, take);
            d->have += take;
            bytes += take;
            count -= take;
        }
        if (last && d->failure == LITRYN_OK)
        {
            store_block(d, true);
        }
    }
    else
    {
        while (count && d->failure == LITRYN_OK)
        {
            if (d->have == SLIDING_BYTES)
            {
                /* compress() left fewer than LOOKAHEAD bytes uncoded, so `at` is past WINDOW. */
                memmove(d->window, d->window + WINDOW, WINDOW);
                advance_base(d, WINDOW);
                d->have -= WINDOW;
                d->at -= WINDOW;
            }
            const size_t room = d->window_size - d->have;
            const size_t take = count < room ? count : room;
            memcpy(d->window + d->have, bytes, take);
            d->have += take;
            bytes += take;
            count -= take;
            compress(d, false);
        }
        if (last && d->failure == LITRYN_OK)
        {
            compress(d, true);
            align_byte(d);
        }
    }
    if (last && d->failure == LITRYN_OK)
    {
        const uint32_t check = d->adler_b << 16 | d->adler_a;
        out_byte(d, (unsigned char)(check >> 24));
        out_byte(d, (unsigned char)(check >> 16));
        out_byte(d, (unsigned char)(check >> 8));
        out_byte(d, (unsigned char)check);
        out_flush(d);
    }
    const litryn_result result = d->failure;
    if (last || result != LITRYN_OK)
    {
        begin_stream(d);
    }
    d->sink = NULL;
    d->context = NULL;
    return result;
}

void litryn_deflate_abandon(litryn_deflate *d)
{
    if (d && d->started)
    {
        begin_stream(d);
    }
}

void litryn_deflate_destroy(litryn_deflate *d)
{
    if (d)
    {
        litryn_deallocate(d->allocator, d, d->bytes, _Alignof(litryn_deflate));
    }
}
