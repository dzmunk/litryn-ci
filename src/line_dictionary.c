#include "line_dictionary.h"
#include "resource_digest.h"
#include <stdint.h>
#include <string.h>

/* The pack (docs/TEXT_COMPOSITION.md "Dictionary line breaking", Packs): the magic and version; the
 * script's stem and the licence identifier, each a length then its bytes; the alphabet, its count
 * then its scalars ascending, each the difference from the one before (a symbol is a position in
 * it, from 1); the trie, its node count then each node's edge count shifted left once with its
 * terminal flag, breadth-first so that the k-th edge leads to node k + 1, then every edge's
 * symbol, ascending within its node; the SHA-256 of every byte before it. Every number is a
 * canonical unsigned LEB128 of at most 32 bits. */
static const unsigned char pack_magic[8] = {'L', 'T', 'R', 'N', 'W', 'O', 'R', 'D'};
#define PACK_VERSION 1u

struct litryn_line_dictionary
{
    litryn_allocator allocator;
    size_t letters, nodes;
    litryn_u32 *alphabet; /* Each symbol's scalar, symbol 1 first. */
    litryn_u32 *first;    /* Node i's edges are [first[i], first[i + 1]); nodes + 1 entries. */
    litryn_u32 *symbols;  /* Each edge's symbol; edge k leads to node k + 1. */
    unsigned char *terminal;
};

static const struct
{
    unsigned char script[4];
    const char *pack;
} scripts[] = {{{'K', 'h', 'm', 'r'}, "khmr"},
               {{'L', 'a', 'o', 'o'}, "laoo"},
               {{'M', 'y', 'm', 'r'}, "mymr"},
               {{'T', 'h', 'a', 'i'}, "thai"}};

const char *litryn_line_dictionary_pack(const unsigned char script[4])
{
    for (size_t i = 0; script && i < sizeof(scripts) / sizeof(*scripts); ++i)
    {
        if (!memcmp(scripts[i].script, script, 4))
        {
            return scripts[i].pack;
        }
    }
    return NULL;
}

typedef struct reader
{
    const unsigned char *at, *end;
    bool bad;
} reader;

/* An unsigned LEB128 number of at most 32 bits, in its shortest form. */
static litryn_u32 next(reader *r)
{
    litryn_u32 value = 0;
    for (unsigned shift = 0; !r->bad; shift += 7)
    {
        if (r->at == r->end || shift > 28)
        {
            break;
        }
        const unsigned char byte = *r->at++;
        if ((shift == 28 && byte > 0x0f) || (shift && byte == 0))
        {
            break;
        }
        value |= (litryn_u32)(byte & 0x7f) << shift;
        if (!(byte & 0x80))
        {
            return value;
        }
    }
    r->bad = true;
    return 0;
}

/* A count of items each taking at least one more byte: never more than the bytes left. */
static litryn_u32 count(reader *r)
{
    const litryn_u32 n = next(r);
    if ((size_t)(r->end - r->at) < n)
    {
        r->bad = true;
        return 0;
    }
    return n;
}

static bool valid_scalar(litryn_u32 c)
{
    return c && c <= 0x10ffff && (c < 0xd800 || c > 0xdfff);
}

void litryn_line_dictionary_destroy(litryn_line_dictionary *d)
{
    if (!d)
    {
        return;
    }
    litryn_deallocate(d->allocator, d->alphabet, d->letters * sizeof(litryn_u32),
                      _Alignof(litryn_u32));
    litryn_deallocate(d->allocator, d->first, (d->nodes + 1) * sizeof(litryn_u32),
                      _Alignof(litryn_u32));
    litryn_deallocate(d->allocator, d->symbols, d->nodes * sizeof(litryn_u32),
                      _Alignof(litryn_u32));
    litryn_deallocate(d->allocator, d->terminal, d->nodes, 1);
    litryn_deallocate(d->allocator, d, sizeof(*d), _Alignof(litryn_line_dictionary));
}

/* The alphabet and the trie, into d (its counts set first, so that destruction frees exactly
 * what was allocated); r->bad for malformed bytes. */
static litryn_result read_sections(reader *r, litryn_line_dictionary *d)
{
    const litryn_u32 letters = count(r);
    if (r->bad || !letters)
    {
        r->bad = true;
        return LITRYN_OK;
    }
    litryn_result s = litryn_allocate(d->allocator, (size_t)letters * sizeof(litryn_u32),
                                      _Alignof(litryn_u32), (void **)&d->alphabet);
    if (s != LITRYN_OK)
    {
        return s;
    }
    d->letters = letters;
    litryn_u32 scalar = 0;
    for (litryn_u32 i = 0; i < letters && !r->bad; ++i)
    {
        const litryn_u32 delta = next(r);
        r->bad = r->bad || !delta || delta > 0x10ffff - scalar || !valid_scalar(scalar + delta);
        scalar += delta;
        d->alphabet[i] = scalar;
    }
    const litryn_u32 nodes = count(r);
    if (r->bad || !nodes || nodes == UINT32_MAX)
    {
        r->bad = true;
        return LITRYN_OK;
    }
    void *first = NULL, *symbols = NULL, *terminal = NULL;
    s = litryn_allocate(d->allocator, ((size_t)nodes + 1) * sizeof(litryn_u32),
                        _Alignof(litryn_u32), &first);
    s = s == LITRYN_OK ? litryn_allocate(d->allocator, (size_t)nodes * sizeof(litryn_u32),
                                         _Alignof(litryn_u32), &symbols)
                       : s;
    s = s == LITRYN_OK ? litryn_allocate(d->allocator, nodes, 1, &terminal) : s;
    if (s != LITRYN_OK)
    {
        if (symbols)
        {
            litryn_deallocate(d->allocator, symbols, (size_t)nodes * sizeof(litryn_u32),
                              _Alignof(litryn_u32));
        }
        if (first)
        {
            litryn_deallocate(d->allocator, first, ((size_t)nodes + 1) * sizeof(litryn_u32),
                              _Alignof(litryn_u32));
        }
        return s;
    }
    d->first = first;
    d->symbols = symbols;
    d->terminal = terminal;
    d->nodes = nodes;
    /* Breadth-first: a node's children follow every earlier node's and come after it, the root
     * ends no word, and every leaf ends one. */
    litryn_u32 edges = 0;
    for (litryn_u32 i = 0; i < nodes && !r->bad; ++i)
    {
        const litryn_u32 word = next(r);
        const litryn_u32 children = word >> 1;
        r->bad = r->bad || children > nodes - 1 - edges || (children && edges < i) ||
                 (!children && !(word & 1)) || (i == 0 && (word & 1));
        d->first[i] = edges;
        d->terminal[i] = (unsigned char)(word & 1);
        edges += children;
    }
    r->bad = r->bad || edges != nodes - 1;
    d->first[nodes] = edges;
    for (litryn_u32 i = 0; i < nodes && !r->bad; ++i)
    {
        for (litryn_u32 k = d->first[i]; k < d->first[i + 1] && !r->bad; ++k)
        {
            const litryn_u32 symbol = next(r);
            r->bad = r->bad || !symbol || symbol > letters ||
                     (k > d->first[i] && symbol <= d->symbols[k - 1]);
            d->symbols[k] = symbol;
        }
    }
    r->bad = r->bad || r->at != r->end;
    return LITRYN_OK;
}

litryn_result litryn_line_dictionary_read(litryn_allocator allocator, const unsigned char *bytes,
                                          size_t length, const char *script, size_t script_length,
                                          litryn_line_dictionary **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) || (!bytes && length) || !script)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = NULL;
    unsigned char digest[32];
    if (length < sizeof(pack_magic) + 32 || memcmp(bytes, pack_magic, sizeof(pack_magic)) ||
        litryn_resource_digest(bytes, length - 32, digest) != LITRYN_OK ||
        memcmp(digest, bytes + length - 32, 32))
    {
        return LITRYN_OK;
    }
    reader r = {.at = bytes + sizeof(pack_magic), .end = bytes + length - 32};
    if (next(&r) != PACK_VERSION)
    {
        return LITRYN_OK;
    }
    const litryn_u32 tag = count(&r);
    if (r.bad || tag != script_length || memcmp(r.at, script, tag))
    {
        return LITRYN_OK;
    }
    r.at += tag;
    const litryn_u32 licence = count(&r);
    for (litryn_u32 i = 0; i < licence && !r.bad; ++i)
    {
        r.bad = r.at[i] < 0x20 || r.at[i] > 0x7e;
    }
    if (r.bad || !licence)
    {
        return LITRYN_OK;
    }
    r.at += licence;
    litryn_line_dictionary *d = NULL;
    litryn_result s =
        litryn_allocate(allocator, sizeof(*d), _Alignof(litryn_line_dictionary), (void **)&d);
    if (s != LITRYN_OK)
    {
        return s;
    }
    *d = (litryn_line_dictionary){.allocator = allocator};
    s = read_sections(&r, d);
    if (s != LITRYN_OK || r.bad)
    {
        litryn_line_dictionary_destroy(d);
        return s;
    }
    *out = d;
    return LITRYN_OK;
}

/* The scalar's symbol, 0 when no word holds it. */
static litryn_u32 symbol_of(const litryn_line_dictionary *d, litryn_u32 scalar)
{
    size_t lo = 0, hi = d->letters;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (d->alphabet[mid] == scalar)
        {
            return (litryn_u32)mid + 1;
        }
        if (d->alphabet[mid] < scalar)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return 0;
}

/* The child of `node` along `symbol`, or 0 (the root is no one's child). */
static litryn_u32 child(const litryn_line_dictionary *d, litryn_u32 node, litryn_u32 symbol)
{
    litryn_u32 lo = d->first[node], hi = d->first[node + 1];
    while (lo < hi)
    {
        const litryn_u32 mid = lo + (hi - lo) / 2;
        if (d->symbols[mid] == symbol)
        {
            return mid + 1;
        }
        if (d->symbols[mid] < symbol)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return 0;
}

static bool repetition_mark(litryn_u32 c)
{
    return c == 0x0e2f || c == 0x0e46 || c == 0x0eaf || c == 0x0ec6;
}

/* The best segmentation from each grapheme position to the run's end. */
typedef struct step
{
    size_t unknown, pieces, next;
    bool word;
} step;

litryn_result litryn_line_dictionary_segment(const litryn_line_dictionary *d,
                                             litryn_allocator allocator, const litryn_u32 *scalars,
                                             size_t count, const size_t *starts, size_t graphemes,
                                             unsigned char *breaks,
                                             litryn_line_dictionary_work *work)
{
    if (!d || !litryn_allocator_is_valid(allocator) || !work || (count && (!scalars || !breaks)) ||
        (graphemes && !starts) || graphemes > count || (count && !graphemes) ||
        (graphemes && starts[0] != 0) || graphemes > SIZE_MAX / sizeof(step) - 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 1; k < graphemes; ++k)
    {
        if (starts[k] <= starts[k - 1] || starts[k] >= count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    step *best = NULL;
    const size_t bytes = (graphemes + 1) * sizeof(step);
    litryn_result s = litryn_allocate(allocator, bytes, _Alignof(step), (void **)&best);
    if (s != LITRYN_OK)
    {
        return s;
    }
    litryn_line_dictionary_work w = {.runs = 1, .graphemes = graphemes};
    best[graphemes] = (step){0};
    for (size_t i = graphemes; i-- > 0;)
    {
        /* One unknown grapheme, then each word from here, the longest last: a tie goes to the
         * boundary furthest along. */
        step b = {best[i + 1].unknown + 1, best[i + 1].pieces + 1, i + 1, false};
        litryn_u32 node = 0;
        size_t k = i + 1;
        for (size_t at = starts[i]; at < count; ++at)
        {
            const litryn_u32 symbol = symbol_of(d, scalars[at]);
            node = symbol ? child(d, node, symbol) : 0;
            if (!node)
            {
                break;
            }
            ++w.steps;
            if (at + 1 == (k < graphemes ? starts[k] : count))
            {
                if (d->terminal[node])
                {
                    const step c = {best[k].unknown, best[k].pieces + 1, k, true};
                    if (c.unknown < b.unknown || (c.unknown == b.unknown && c.pieces <= b.pieces))
                    {
                        b = c;
                    }
                }
                ++k;
            }
        }
        best[i] = b;
    }
    memset(breaks, 0, count);
    bool unknown = false;
    for (size_t i = 0; i < graphemes; i = best[i].next)
    {
        w.words += best[i].word;
        w.unknown += best[i].word ? 0 : best[i].next - i;
        if (i && (best[i].word || !unknown) && !repetition_mark(scalars[starts[i]]))
        {
            breaks[starts[i]] = 1;
        }
        unknown = !best[i].word;
    }
    litryn_deallocate(allocator, best, bytes, _Alignof(step));
    work->runs += w.runs;
    work->graphemes += w.graphemes;
    work->steps += w.steps;
    work->words += w.words;
    work->unknown += w.unknown;
    return LITRYN_OK;
}
