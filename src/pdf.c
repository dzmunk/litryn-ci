#include "pdf.h"
#include "hexadecimal.h"
#include "icc.h"

#include <stddef.h>
#include <string.h>

/* ---- Inflate (RFC 1950 and 1951) ------------------------------------------------------------
 * Canonical Huffman decoding a bit at a time, as zlib's reference `puff` does, with zlib's own
 * rules for what is refused: an over-subscribed code, an incomplete one other than a single code
 * of one bit for literals or distances, a code-length code that is incomplete, no end-of-block
 * code, too many symbols, a distance before the start of the output. */

typedef struct inflater
{
    const unsigned char *in;
    size_t count, at;
    uint32_t held;
    unsigned bits;
    unsigned char *out;
    size_t capacity, length;
    litryn_result failed;
} inflater;

typedef struct huffman
{
    uint16_t count[16];
    uint16_t symbol[288];
} huffman;

static bool take_bits(inflater *s, unsigned need, uint32_t *value)
{
    while (s->bits < need)
    {
        if (s->at == s->count)
        {
            s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
        s->held |= (uint32_t)s->in[s->at++] << s->bits;
        s->bits += 8;
    }
    *value = s->held & ((UINT32_C(1) << need) - 1u);
    s->held = need == 32 ? 0 : s->held >> need;
    s->bits -= need;
    return true;
}

/* Returns the codes left unused (0 complete), or -1 when over-subscribed. */
static int construct(huffman *h, const uint8_t *lengths, size_t n)
{
    memset(h->count, 0, sizeof(h->count));
    for (size_t s = 0; s < n; ++s)
    {
        ++h->count[lengths[s]];
    }
    if (h->count[0] == n)
    {
        return 0;
    }
    int left = 1;
    for (size_t len = 1; len < 16; ++len)
    {
        left <<= 1;
        left -= h->count[len];
        if (left < 0)
        {
            return -1;
        }
    }
    uint16_t offsets[16];
    offsets[1] = 0;
    for (size_t len = 1; len < 15; ++len)
    {
        offsets[len + 1] = (uint16_t)(offsets[len] + h->count[len]);
    }
    for (size_t s = 0; s < n; ++s)
    {
        if (lengths[s])
        {
            h->symbol[offsets[lengths[s]]++] = (uint16_t)s;
        }
    }
    return left;
}

static bool decode_symbol(inflater *s, const huffman *h, unsigned *out)
{
    int code = 0;
    int first = 0;
    int index = 0;
    for (size_t len = 1; len < 16; ++len)
    {
        uint32_t bit;
        if (!take_bits(s, 1, &bit))
        {
            return false;
        }
        code |= (int)bit;
        const int count = h->count[len];
        if (code - count < first)
        {
            *out = h->symbol[index + (code - first)];
            return true;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
    return false;
}

static bool emit(inflater *s, unsigned char byte)
{
    if (s->length == s->capacity)
    {
        s->failed = LITRYN_ERROR_LIMIT;
        return false;
    }
    s->out[s->length++] = byte;
    return true;
}

static bool codes(inflater *s, const huffman *lengths, const huffman *distances)
{
    static const uint16_t base[29] = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                      15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                      67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                      2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[30] = {
        1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dextra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;)
    {
        unsigned symbol;
        if (!decode_symbol(s, lengths, &symbol))
        {
            return false;
        }
        if (symbol < 256)
        {
            if (!emit(s, (unsigned char)symbol))
            {
                return false;
            }
            continue;
        }
        if (symbol == 256)
        {
            return true;
        }
        symbol -= 257;
        if (symbol >= 29)
        {
            s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
        uint32_t more;
        if (!take_bits(s, extra[symbol], &more))
        {
            return false;
        }
        const size_t length = base[symbol] + more;
        unsigned d;
        if (!decode_symbol(s, distances, &d))
        {
            return false;
        }
        if (d >= 30 || !take_bits(s, dextra[d], &more))
        {
            s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
        const size_t distance = dbase[d] + more;
        if (distance > s->length)
        {
            s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
        for (size_t k = 0; k < length; ++k)
        {
            if (!emit(s, s->out[s->length - distance]))
            {
                return false;
            }
        }
    }
}

static bool stored(inflater *s)
{
    s->held = 0;
    s->bits = 0;
    if (s->count - s->at < 4)
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    const unsigned length = s->in[s->at] | (unsigned)s->in[s->at + 1] << 8;
    const unsigned check = s->in[s->at + 2] | (unsigned)s->in[s->at + 3] << 8;
    s->at += 4;
    if ((length ^ 0xFFFFu) != check || s->count - s->at < length)
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    if (s->capacity - s->length < length)
    {
        s->failed = LITRYN_ERROR_LIMIT;
        return false;
    }
    if (length) /* An empty stored block into no output buffer copies nothing. */
    {
        memcpy(s->out + s->length, s->in + s->at, length);
    }
    s->length += length;
    s->at += length;
    return true;
}

static bool fixed(inflater *s)
{
    uint8_t lengths[320];
    size_t k = 0;
    for (; k < 144; ++k)
    {
        lengths[k] = 8;
    }
    for (; k < 256; ++k)
    {
        lengths[k] = 9;
    }
    for (; k < 280; ++k)
    {
        lengths[k] = 7;
    }
    for (; k < 288; ++k)
    {
        lengths[k] = 8;
    }
    for (; k < 318; ++k)
    {
        lengths[k] = 5;
    }
    huffman lit;
    huffman dist;
    (void)construct(&lit, lengths, 288);
    (void)construct(&dist, lengths + 288, 30);
    return codes(s, &lit, &dist);
}

/* One code of one bit, the only incomplete code zlib admits for literals or distances. */
static bool single(const huffman *h)
{
    unsigned longer = 0;
    for (size_t len = 2; len < 16; ++len)
    {
        longer += h->count[len];
    }
    return h->count[1] == 1 && !longer;
}

static bool dynamic(inflater *s)
{
    static const uint8_t order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                      11, 4,  12, 3, 13, 2, 14, 1, 15};
    uint32_t hlit;
    uint32_t hdist;
    uint32_t hclen;
    if (!take_bits(s, 5, &hlit) || !take_bits(s, 5, &hdist) || !take_bits(s, 4, &hclen))
    {
        return false;
    }
    hlit += 257;
    hdist += 1;
    hclen += 4;
    if (hlit > 286 || hdist > 30)
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    uint8_t lengths[316] = {0};
    for (size_t k = 0; k < hclen; ++k)
    {
        uint32_t v;
        if (!take_bits(s, 3, &v))
        {
            return false;
        }
        lengths[order[k]] = (uint8_t)v;
    }
    huffman lit;
    huffman dist;
    if (construct(&lit, lengths, 19) != 0)
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    memset(lengths, 0, 19);
    for (size_t k = 0; k < hlit + hdist;)
    {
        unsigned symbol;
        if (!decode_symbol(s, &lit, &symbol))
        {
            return false;
        }
        if (symbol < 16)
        {
            lengths[k++] = (uint8_t)symbol;
            continue;
        }
        uint8_t repeated = 0;
        uint32_t times;
        if (symbol == 16)
        {
            if (k == 0)
            {
                s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
                return false;
            }
            repeated = lengths[k - 1];
            if (!take_bits(s, 2, &times))
            {
                return false;
            }
            times += 3;
        }
        else if (symbol == 17)
        {
            if (!take_bits(s, 3, &times))
            {
                return false;
            }
            times += 3;
        }
        else
        {
            if (!take_bits(s, 7, &times))
            {
                return false;
            }
            times += 11;
        }
        if (k + times > hlit + hdist)
        {
            s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
            return false;
        }
        while (times--)
        {
            lengths[k++] = repeated;
        }
    }
    if (lengths[256] == 0)
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    /* Incomplete codes only as a single one-bit code (zlib's inflate_table). */
    const int lit_left = construct(&lit, lengths, hlit);
    const int dist_left = construct(&dist, lengths + hlit, hdist);
    if (lit_left < 0 || dist_left < 0 || (lit_left > 0 && !single(&lit)) ||
        (dist_left > 0 && !single(&dist)))
    {
        s->failed = LITRYN_ERROR_INVALID_ARGUMENT;
        return false;
    }
    return codes(s, &lit, &dist);
}

litryn_result litryn_pdf_inflate(const unsigned char *in, size_t count, unsigned char *out,
                                 size_t capacity, size_t *written)
{
    if (!in || !written || (!out && capacity))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *written = 0;
    if (count < 2 || (in[0] & 15) != 8 || (in[0] >> 4) > 7 || (in[1] & 32) ||
        ((unsigned)in[0] * 256u + in[1]) % 31u)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    inflater s = {.in = in, .count = count, .at = 2, .out = out, .capacity = capacity};
    for (uint32_t last = 0; !last;)
    {
        uint32_t type;
        if (!take_bits(&s, 1, &last) || !take_bits(&s, 2, &type))
        {
            return s.failed;
        }
        const bool done = type == 0   ? stored(&s)
                          : type == 1 ? fixed(&s)
                          : type == 2 ? dynamic(&s)
                                      : (s.failed = LITRYN_ERROR_INVALID_ARGUMENT, false);
        if (!done)
        {
            return s.failed;
        }
    }
    /* The rest of the last byte, then the Adler-32 of what came out. */
    s.held = 0;
    s.bits = 0;
    if (s.count - s.at < 4)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t k = 0; k < s.length; ++k)
    {
        a = (a + s.out[k]) % 65521u;
        b = (b + a) % 65521u;
    }
    const uint32_t stated = (uint32_t)s.in[s.at] << 24 | (uint32_t)s.in[s.at + 1] << 16 |
                            (uint32_t)s.in[s.at + 2] << 8 | s.in[s.at + 3];
    if (stated != (b << 16 | a))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *written = s.length;
    return LITRYN_OK;
}

/* ---- Reader state --------------------------------------------------------------------------- */

/* Nested arrays and dictionaries in one value: read at this depth, a value takes about 70 KiB of
 * stack (litryn.pdf's nesting; docs/VALIDATION.md "Stack"). */
#define PDF_DEPTH 32u
#define PDF_SECTIONS 64u /* Cross-reference sections through /Prev and /XRefStm. */
#define PDF_TREE 64u     /* Page tree levels. */
#define PDF_TAIL 1024u   /* Where startxref is looked for, from the end. */

typedef struct entry
{
    uint64_t offset; /* Type 1: the byte offset; type 2: the object stream's number. */
    uint32_t index;  /* Type 2: the index inside it. */
    uint16_t generation;
    uint8_t type; /* 0 free or absent, 1 in the file, 2 in an object stream. */
    bool set;
} entry;

typedef struct packed
{
    size_t number;
    unsigned char *data;
    size_t length, capacity;
    size_t count, first;
    size_t *pairs; /* count pairs of object number and offset. */
} packed;

typedef enum kind
{
    V_NULL,
    V_BOOL,
    V_INT,
    V_REAL,
    V_NAME,
    V_STRING,
    V_ARRAY,
    V_DICT,
    V_REF
} kind;

/* A value inside `base` (the file, or an object stream's decoded bytes): [start, end). */
typedef struct value
{
    const unsigned char *base;
    size_t limit; /* The bytes base holds. */
    size_t start, end;
    kind kind;
    int64_t integer; /* V_INT; V_REF: the object number. */
    uint32_t generation;
} value;

/* A loaded object: its value, and for a stream its data inside the file. */
typedef struct object
{
    value v;
    bool stream;
    size_t data, length;
} object;

typedef struct reader
{
    litryn_allocator allocator;
    const unsigned char *bytes;
    size_t count;
    size_t budget, live, peak;
    litryn_result result;
    litryn_pdf_refusal why;
    entry *entries;
    size_t size;
    packed *streams;
    size_t stream_count, stream_capacity;
    unsigned loading; /* Loads nested inside one another (load). */
    /* The walk: each object's place in the output (SIZE_MAX: not reached), in order. */
    size_t *place;
    size_t *queue;
    size_t queued;
    bool *visited; /* Page tree nodes seen. */
    litryn_pdf_page *page;
    bool package;
    /* litryn_pdf_page_pdfx: what PDF/X-4 output cannot take, the Type 3 glyph procedures whose
     * content is read and the ICC profiles read (per object, allocated with place). DeviceRGB is
     * characterised (PDF 1.7 8.6.5.6, default colour spaces) when every resource dictionary
     * holds a CIE-based DefaultRGB (`rgb_bare` false) and no transparency group blends in it. */
    bool pdfx;
    unsigned x4;
    bool *glyphs;
    bool *profiles;
    bool rgb_bare, rgb_group;
} reader;

static bool refuse(reader *r, litryn_pdf_refusal why)
{
    if (r->result == LITRYN_OK)
    {
        r->why = why;
        r->result = why == LITRYN_PDF_BOUND ? LITRYN_ERROR_LIMIT : LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return false;
}

static bool grab(reader *r, size_t size, void **out)
{
    *out = NULL;
    if (!size)
    {
        return true;
    }
    if (size > r->budget - r->live)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    const litryn_result made = litryn_allocate(r->allocator, size, _Alignof(max_align_t), out);
    if (made != LITRYN_OK)
    {
        if (r->result == LITRYN_OK)
        {
            r->result = made;
        }
        return false;
    }
    r->live += size;
    r->peak = r->live > r->peak ? r->live : r->peak;
    return true;
}

static void drop(reader *r, void *memory, size_t size)
{
    if (memory && size)
    {
        litryn_deallocate(r->allocator, memory, size, _Alignof(max_align_t));
        r->live -= size;
    }
}

/* Grows *buffer (holding `length` of `*capacity`) to hold `need` more. */
static bool grow(reader *r, void **buffer, size_t *capacity, size_t length, size_t need,
                 size_t element)
{
    if (need <= *capacity - length)
    {
        return true;
    }
    if (need > SIZE_MAX / element - length)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    size_t next = *capacity ? *capacity : 16;
    while (next < length + need)
    {
        if (next > SIZE_MAX / 2 / element)
        {
            return refuse(r, LITRYN_PDF_BOUND);
        }
        next *= 2;
    }
    void *moved;
    if (!grab(r, next * element, &moved))
    {
        return false;
    }
    if (length)
    {
        memcpy(moved, *buffer, length * element);
    }
    drop(r, *buffer, *capacity * element);
    *buffer = moved;
    *capacity = next;
    return true;
}

/* ---- Lexing --------------------------------------------------------------------------------- */

static bool is_space(unsigned char c)
{
    return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

static bool is_delimiter(unsigned char c)
{
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' ||
           c == '}' || c == '/' || c == '%';
}

static bool is_regular(unsigned char c)
{
    return !is_space(c) && !is_delimiter(c);
}

typedef enum token_kind
{
    T_END,
    T_ERROR,
    T_INT,
    T_REAL,
    T_NAME,
    T_STRING,
    T_ARRAY_OPEN,
    T_ARRAY_CLOSE,
    T_DICT_OPEN,
    T_DICT_CLOSE,
    T_KEYWORD
} token_kind;

typedef struct token
{
    token_kind kind;
    size_t start, end;
    int64_t integer;
} token;

static void skip_space(const unsigned char *b, size_t n, size_t *at)
{
    while (*at < n)
    {
        if (is_space(b[*at]))
        {
            ++*at;
        }
        else if (b[*at] == '%')
        {
            while (*at < n && b[*at] != 10 && b[*at] != 13)
            {
                ++*at;
            }
        }
        else
        {
            return;
        }
    }
}

static token lex(const unsigned char *b, size_t n, size_t *at)
{
    skip_space(b, n, at);
    token t = {.kind = T_END, .start = *at, .end = *at};
    if (*at == n)
    {
        return t;
    }
    const unsigned char c = b[*at];
    size_t k = *at;
    t.kind = T_ERROR;
    if (c == '[' || c == ']')
    {
        t.kind = c == '[' ? T_ARRAY_OPEN : T_ARRAY_CLOSE;
        ++k;
    }
    else if (c == '<' && k + 1 < n && b[k + 1] == '<')
    {
        t.kind = T_DICT_OPEN;
        k += 2;
    }
    else if (c == '>')
    {
        if (k + 1 < n && b[k + 1] == '>')
        {
            t.kind = T_DICT_CLOSE;
            k += 2;
        }
    }
    else if (c == '<')
    {
        for (++k; k < n && b[k] != '>'; ++k)
        {
            if (litryn_hexadecimal(b[k]) < 0 && !is_space(b[k]))
            {
                break;
            }
        }
        if (k < n && b[k] == '>')
        {
            t.kind = T_STRING;
            ++k;
        }
    }
    else if (c == '(')
    {
        size_t depth = 0;
        for (; k < n; ++k)
        {
            if (b[k] == '\\')
            {
                ++k;
            }
            else if (b[k] == '(')
            {
                ++depth;
            }
            else if (b[k] == ')' && --depth == 0)
            {
                break;
            }
        }
        if (k < n)
        {
            t.kind = T_STRING;
            ++k;
        }
        k = k > n ? n : k;
    }
    else if (c == '/')
    {
        for (++k; k < n && is_regular(b[k]); ++k)
        {
            if (b[k] == '#' && (k + 2 >= n || litryn_hexadecimal(b[k + 1]) < 0 ||
                                litryn_hexadecimal(b[k + 2]) < 0))
            {
                break;
            }
        }
        if (k == n || !is_regular(b[k]))
        {
            t.kind = T_NAME;
        }
    }
    else if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9'))
    {
        bool digits = false;
        bool point = false;
        bool big = false;
        int64_t v = 0;
        k += c == '+' || c == '-';
        for (; k < n && is_regular(b[k]); ++k)
        {
            if (b[k] == '.' && !point)
            {
                point = true;
            }
            else if (b[k] >= '0' && b[k] <= '9')
            {
                digits = true;
                if (!point)
                {
                    big = big || v > (INT64_MAX - 9) / 10;
                    v = big ? v : v * 10 + (b[k] - '0');
                }
            }
            else
            {
                digits = false;
                break;
            }
        }
        if (digits)
        {
            t.kind = point || big ? T_REAL : T_INT;
            t.integer = c == '-' ? -v : v;
        }
    }
    else if (is_regular(c))
    {
        while (k < n && is_regular(b[k]))
        {
            ++k;
        }
        t.kind = T_KEYWORD;
    }
    if (k == *at)
    {
        ++k; /* An error still moves on. */
    }
    t.end = k;
    *at = k;
    return t;
}

static bool keyword(const unsigned char *b, token t, const char *word)
{
    const size_t n = strlen(word);
    return t.kind == T_KEYWORD && t.end - t.start == n && !memcmp(b + t.start, word, n);
}

/* Whether a name token (with its slash) spells `word`, #xx escapes decoded. */
static bool name_is(const unsigned char *b, size_t start, size_t end, const char *word)
{
    size_t k = start + 1;
    for (; *word; ++word)
    {
        if (k == end)
        {
            return false;
        }
        int c = b[k];
        if (c == '#')
        {
            c = litryn_hexadecimal(b[k + 1]) * 16 + litryn_hexadecimal(b[k + 2]);
            k += 2;
        }
        if (c != (unsigned char)*word)
        {
            return false;
        }
        ++k;
    }
    return k == end;
}

static bool value_name(value v, const char *word)
{
    return v.kind == V_NAME && name_is(v.base, v.start, v.end, word);
}

/* ---- Values --------------------------------------------------------------------------------- */

/* One value at *at of b[0, n), which ends with it. */
static bool parse(reader *r, const unsigned char *b, size_t n, size_t *at, value *out,
                  unsigned depth)
{
    if (depth > PDF_DEPTH)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    const token t = lex(b, n, at);
    *out = (value){.base = b, .limit = n, .start = t.start, .end = t.end, .kind = V_NULL};
    switch (t.kind)
    {
        case T_INT:
        {
            out->kind = V_INT;
            out->integer = t.integer;
            /* `N G R` is a reference. */
            size_t ahead = *at;
            const token g = lex(b, n, &ahead);
            if (g.kind == T_INT && t.integer > 0 && g.integer >= 0)
            {
                const token R = lex(b, n, &ahead);
                if (keyword(b, R, "R"))
                {
                    if (g.integer > 65535)
                    {
                        return refuse(r, LITRYN_PDF_MALFORMED);
                    }
                    out->kind = V_REF;
                    out->generation = (uint32_t)g.integer;
                    out->end = R.end;
                    *at = ahead;
                }
            }
            return true;
        }
        case T_REAL:
            out->kind = V_REAL;
            return true;
        case T_NAME:
            out->kind = V_NAME;
            return true;
        case T_STRING:
            out->kind = V_STRING;
            return true;
        case T_ARRAY_OPEN:
        case T_DICT_OPEN:
        {
            const bool dict = t.kind == T_DICT_OPEN;
            for (;;)
            {
                size_t peek = *at;
                const token next = lex(b, n, &peek);
                if (next.kind == (dict ? T_DICT_CLOSE : T_ARRAY_CLOSE))
                {
                    *at = peek;
                    out->kind = dict ? V_DICT : V_ARRAY;
                    out->end = next.end;
                    return true;
                }
                if (dict)
                {
                    if (next.kind != T_NAME)
                    {
                        return refuse(r, LITRYN_PDF_MALFORMED);
                    }
                    *at = peek;
                }
                value inner;
                if (!parse(r, b, n, at, &inner, depth + 1))
                {
                    return false;
                }
            }
        }
        case T_KEYWORD:
            if (keyword(b, t, "true") || keyword(b, t, "false"))
            {
                out->kind = V_BOOL;
                return true;
            }
            if (keyword(b, t, "null"))
            {
                return true;
            }
            return refuse(r, LITRYN_PDF_MALFORMED);
        default:
            return refuse(r, LITRYN_PDF_MALFORMED);
    }
}

/* The value of `key` in dictionary d; V_NULL when it has none. */
static bool get(reader *r, value d, const char *key, value *out)
{
    *out = (value){.base = d.base, .limit = d.limit, .kind = V_NULL};
    if (d.kind != V_DICT)
    {
        return true;
    }
    size_t at = d.start + 2;
    for (;;)
    {
        const token t = lex(d.base, d.end, &at);
        if (t.kind != T_NAME)
        {
            return true; /* The closing >>: parse checked the rest. */
        }
        value v;
        if (!parse(r, d.base, d.end, &at, &v, 1))
        {
            return false;
        }
        if (name_is(d.base, t.start, t.end, key))
        {
            *out = v;
            out->limit = d.limit;
            return true;
        }
    }
}

/* Element k of array a, or the k-th value: false past its end (with no refusal). */
static bool element(reader *r, value a, size_t *at, value *out)
{
    if (*at == 0)
    {
        *at = a.start + 1;
    }
    size_t peek = *at;
    const token t = lex(a.base, a.end, &peek);
    if (t.kind == T_ARRAY_CLOSE || t.kind == T_END)
    {
        return false;
    }
    if (!parse(r, a.base, a.end, at, out, 1))
    {
        return false;
    }
    out->limit = a.limit;
    return true;
}

/* ---- Objects -------------------------------------------------------------------------------- */

static bool load(reader *r, size_t number, uint32_t generation, object *out);

static bool resolve(reader *r, value v, value *out)
{
    if (v.kind != V_REF)
    {
        *out = v;
        return true;
    }
    object o;
    if (!load(r, (size_t)v.integer, v.generation, &o))
    {
        return false;
    }
    *out = o.v;
    return true;
}

/* A whole number, written directly or as a reference to one. */
static bool integer_of(reader *r, value v, int64_t *out)
{
    value d;
    if (!resolve(r, v, &d))
    {
        return false;
    }
    if (d.kind != V_INT)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    *out = d.integer;
    return true;
}

/* An object at a type 1 entry: `N G obj`, its value, and for a dictionary followed by `stream` its
 * data, /Length bytes from the line after the keyword, then `endstream` and `endobj`. */
static bool load_direct(reader *r, size_t number, const entry *e, object *out)
{
    if (e->offset >= r->count)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t at = (size_t)e->offset;
    const token n = lex(r->bytes, r->count, &at);
    const token g = lex(r->bytes, r->count, &at);
    const token o = lex(r->bytes, r->count, &at);
    if (n.kind != T_INT || g.kind != T_INT || !keyword(r->bytes, o, "obj") ||
        n.integer != (int64_t)number || g.integer != e->generation || n.start != e->offset)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    *out = (object){0};
    if (!parse(r, r->bytes, r->count, &at, &out->v, 0))
    {
        return false;
    }
    token next = lex(r->bytes, r->count, &at);
    if (out->v.kind == V_DICT && keyword(r->bytes, next, "stream"))
    {
        /* The keyword's line ends with LF or CR LF; the data starts after it. */
        size_t data = next.end;
        if (data < r->count && r->bytes[data] == 13)
        {
            ++data;
        }
        if (data >= r->count || r->bytes[data] != 10)
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        ++data;
        value length;
        int64_t bytes = 0;
        if (!get(r, out->v, "Length", &length) || !integer_of(r, length, &bytes))
        {
            return false;
        }
        if (bytes < 0 || (uint64_t)bytes > r->count - data)
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        out->stream = true;
        out->data = data;
        out->length = (size_t)bytes;
        at = data + (size_t)bytes;
        next = lex(r->bytes, r->count, &at);
        if (!keyword(r->bytes, next, "endstream"))
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        next = lex(r->bytes, r->count, &at);
    }
    return keyword(r->bytes, next, "endobj") || refuse(r, LITRYN_PDF_MALFORMED);
}

static bool decode(reader *r, const object *o, bool predicted, unsigned char **out, size_t *length,
                   size_t *capacity);

/* Object stream `number`, decoded once and kept. */
static bool object_stream(reader *r, size_t number, packed **out)
{
    for (size_t i = 0; i < r->stream_count; ++i)
    {
        if (r->streams[i].number == number)
        {
            *out = &r->streams[i];
            return true;
        }
    }
    if (number >= r->size || r->entries[number].type != 1)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    object o = {0};
    if (!load_direct(r, number, &r->entries[number], &o))
    {
        return false;
    }
    value type;
    value count;
    value first;
    if (!o.stream || !get(r, o.v, "Type", &type) || !value_name(type, "ObjStm") ||
        !get(r, o.v, "N", &count) || !get(r, o.v, "First", &first))
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    int64_t n = 0;
    int64_t start = 0;
    if (!integer_of(r, count, &n) || !integer_of(r, first, &start))
    {
        return false;
    }
    /* Decoded before it is kept: decoding may load other object streams, which move the list. */
    packed made = {.number = number};
    if (!decode(r, &o, true, &made.data, &made.length, &made.capacity))
    {
        return false;
    }
    if (!grow(r, (void **)&r->streams, &r->stream_capacity, r->stream_count, 1, sizeof(packed)))
    {
        drop(r, made.data, made.capacity);
        return false;
    }
    packed *p = &r->streams[r->stream_count++];
    *p = made;
    if (n < 0 || start < 0 || (uint64_t)start > p->length || (uint64_t)n > p->length / 4)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    p->count = (size_t)n;
    p->first = (size_t)start;
    if (!grab(r, p->count * 2 * sizeof(size_t), (void **)&p->pairs) || (p->count && !p->pairs))
    {
        return false;
    }
    size_t at = 0;
    for (size_t k = 0; k < p->count; ++k)
    {
        const token a = lex(p->data, p->first, &at);
        const token b = lex(p->data, p->first, &at);
        if (a.kind != T_INT || b.kind != T_INT || a.integer <= 0 || b.integer < 0 ||
            (uint64_t)b.integer >= p->length - p->first)
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        p->pairs[2 * k] = (size_t)a.integer;
        p->pairs[2 * k + 1] = p->first + (size_t)b.integer;
    }
    *out = p;
    return true;
}

static bool load_inner(reader *r, size_t number, uint32_t generation, object *out);

/* Loads nest only through what a load itself reads (a stream's /Length, an object stream's
 * filter and counts): bounded, so a loop of them refuses. */
static bool load(reader *r, size_t number, uint32_t generation, object *out)
{
    if (r->loading >= 8)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    ++r->loading;
    const bool loaded = load_inner(r, number, generation, out);
    --r->loading;
    return loaded;
}

static bool load_inner(reader *r, size_t number, uint32_t generation, object *out)
{
    *out = (object){.v = {.base = r->bytes, .limit = r->count, .kind = V_NULL}};
    if (number == 0 || number >= r->size)
    {
        return true; /* An absent object is null. */
    }
    const entry *e = &r->entries[number];
    if (e->type == 0 || e->generation != generation)
    {
        return true;
    }
    if (e->type == 1)
    {
        return load_direct(r, number, e, out);
    }
    packed *p;
    if (!object_stream(r, (size_t)e->offset, &p))
    {
        return false;
    }
    if (e->index >= p->count || p->pairs[2 * (size_t)e->index] != number)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t at = p->pairs[2 * e->index + 1];
    if (!parse(r, p->data, p->length, &at, &out->v, 0))
    {
        return false;
    }
    /* Streams are never inside an object stream. */
    const token next = lex(p->data, p->length, &at);
    return !keyword(p->data, next, "stream") || refuse(r, LITRYN_PDF_MALFORMED);
}

/* A stream's data decoded: none or FlateDecode (alone or a one-element array), with PNG
 * predictors on 8-bit samples when `predicted`. The result is a fresh allocation. */
static bool decode_into(reader *r, const object *o, bool predicted, unsigned char **out,
                        size_t *length, size_t *capacity);

static bool decode(reader *r, const object *o, bool predicted, unsigned char **out, size_t *length,
                   size_t *capacity)
{
    if (decode_into(r, o, predicted, out, length, capacity))
    {
        return true;
    }
    drop(r, *out, *capacity);
    *out = NULL;
    *length = *capacity = 0;
    return false;
}

static bool decode_into(reader *r, const object *o, bool predicted, unsigned char **out,
                        size_t *length, size_t *capacity)
{
    *out = NULL;
    *length = *capacity = 0;
    value filter;
    value parms;
    if (!get(r, o->v, "Filter", &filter) || !resolve(r, filter, &filter) ||
        !get(r, o->v, "DecodeParms", &parms) || !resolve(r, parms, &parms))
    {
        return false;
    }
    /* One filter, alone or as a one-element array, its parameters likewise. */
    value f = filter;
    value p = parms;
    for (size_t k = 0; k < 2; ++k)
    {
        value *v = k ? &p : &f;
        if (v->kind != V_ARRAY)
        {
            continue;
        }
        const value a = *v;
        size_t at = 0;
        value second;
        if (!element(r, a, &at, v))
        {
            *v = (value){.kind = V_NULL};
        }
        else if (element(r, a, &at, &second))
        {
            return refuse(r, LITRYN_PDF_FILTER);
        }
        if (r->result != LITRYN_OK || !resolve(r, *v, v))
        {
            return false;
        }
    }
    if (f.kind != V_NULL && !value_name(f, "FlateDecode"))
    {
        return refuse(r, LITRYN_PDF_FILTER);
    }
    if (f.kind == V_NULL)
    {
        if (!grab(r, o->length ? o->length : 1, (void **)out))
        {
            return false;
        }
        *capacity = o->length ? o->length : 1;
        memcpy(*out, r->bytes + o->data, o->length);
        *length = o->length;
        return p.kind == V_NULL || refuse(r, LITRYN_PDF_MALFORMED);
    }
    /* Inflate into a buffer doubled until it holds the stream, within the budget and within what
     * deflate can make of the stream's bytes (at most 1032 for each, RFC 1951's longest match per
     * shortest code): a format bound scaled to the input, never a fixed one. */
    const size_t most = o->length > (SIZE_MAX - 1024) / 1032 ? SIZE_MAX : o->length * 1032 + 1024;
    size_t size = o->length < 512 ? 1024 : o->length * 2;
    for (;;)
    {
        if (!grab(r, size, (void **)out))
        {
            return false;
        }
        *capacity = size;
        const litryn_result inflated =
            litryn_pdf_inflate(r->bytes + o->data, o->length, *out, size, length);
        if (inflated == LITRYN_OK)
        {
            break;
        }
        drop(r, *out, size);
        *out = NULL;
        *capacity = 0;
        if (inflated != LITRYN_ERROR_LIMIT)
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        if (size >= most || size > (r->budget - r->live) / 2)
        {
            return refuse(r, LITRYN_PDF_BOUND);
        }
        size = size > most / 2 ? most : size * 2;
    }
    if (p.kind == V_NULL)
    {
        return true;
    }
    if (p.kind != V_DICT)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    value predictor;
    value colors;
    value bits;
    value columns;
    int64_t pv = 1;
    int64_t cv = 1;
    int64_t bv = 8;
    int64_t wv = 1;
    if (!get(r, p, "Predictor", &predictor) || !get(r, p, "Colors", &colors) ||
        !get(r, p, "BitsPerComponent", &bits) || !get(r, p, "Columns", &columns) ||
        (predictor.kind != V_NULL && !integer_of(r, predictor, &pv)) ||
        (colors.kind != V_NULL && !integer_of(r, colors, &cv)) ||
        (bits.kind != V_NULL && !integer_of(r, bits, &bv)) ||
        (columns.kind != V_NULL && !integer_of(r, columns, &wv)))
    {
        return false;
    }
    if (pv == 1)
    {
        return true;
    }
    if (!predicted || pv < 10 || pv > 15 || bv != 8 || cv < 1 || cv > 4)
    {
        return refuse(r, LITRYN_PDF_FILTER);
    }
    if (wv < 1 || (uint64_t)wv > *length)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    /* PNG rows, each led by its filter type, undone in place: row i lands at i * row. */
    const size_t bpp = (size_t)cv;
    const size_t row = (size_t)wv * bpp;
    if (*length % (row + 1))
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    unsigned char *d = *out;
    const size_t rows = *length / (row + 1);
    for (size_t i = 0; i < rows; ++i)
    {
        const unsigned char type = d[i * (row + 1)];
        const unsigned char *in = d + i * (row + 1) + 1;
        unsigned char *line = d + i * row;
        const unsigned char *prior = i ? d + (i - 1) * row : NULL;
        if (type > 4)
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        for (size_t k = 0; k < row; ++k)
        {
            const int a = k >= bpp ? line[k - bpp] : 0;
            const int b = prior ? prior[k] : 0;
            const int c = prior && k >= bpp ? prior[k - bpp] : 0;
            int add = 0;
            if (type == 1)
            {
                add = a;
            }
            else if (type == 2)
            {
                add = b;
            }
            else if (type == 3)
            {
                add = (a + b) / 2;
            }
            else if (type == 4)
            {
                const int pa = b - c < 0 ? c - b : b - c;
                const int pb = a - c < 0 ? c - a : a - c;
                const int pc = a + b - 2 * c < 0 ? 2 * c - a - b : a + b - 2 * c;
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            line[k] = (unsigned char)(in[k] + add);
        }
    }
    *length = rows * row;
    return true;
}

/* ---- Cross-reference sections --------------------------------------------------------------- */

static uint64_t field(const unsigned char *at, int64_t width)
{
    uint64_t v = 0;
    for (int64_t k = 0; k < width; ++k)
    {
        v = v << 8 | at[k];
    }
    return v;
}

/* Sets entry `number` unless a newer section set it. */
static bool set_entry(reader *r, uint64_t number, entry e)
{
    if (number >= r->size)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!r->entries[number].set)
    {
        e.set = true;
        r->entries[number] = e;
    }
    return true;
}

/* The newest trailer's /Size gives the entries; every older section must fit them. */
static bool size_entries(reader *r, value trailer)
{
    if (r->entries)
    {
        return true;
    }
    value size;
    int64_t n = 0;
    if (!get(r, trailer, "Size", &size) || !integer_of(r, size, &n))
    {
        return false;
    }
    if (n < 1 || (uint64_t)n > SIZE_MAX / sizeof(entry))
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    r->size = (size_t)n;
    if (!grab(r, r->size * sizeof(entry), (void **)&r->entries))
    {
        return false;
    }
    memset(r->entries, 0, r->size * sizeof(entry));
    return true;
}

static bool trailer_checks(reader *r, value trailer)
{
    value encrypt;
    if (!get(r, trailer, "Encrypt", &encrypt))
    {
        return false;
    }
    return encrypt.kind == V_NULL || refuse(r, LITRYN_PDF_ENCRYPTED);
}

/* A cross-reference stream at `offset`: its entries, its dictionary as the trailer. */
static bool xref_stream(reader *r, size_t offset, value *trailer)
{
    size_t at = offset;
    const token n = lex(r->bytes, r->count, &at);
    if (n.kind != T_INT || n.integer <= 0)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    entry held = {.offset = offset, .type = 1};
    size_t g = at;
    const token gen = lex(r->bytes, r->count, &g);
    if (gen.kind != T_INT || gen.integer < 0 || gen.integer > 65535)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    held.generation = (uint16_t)gen.integer;
    object o;
    if (!load_direct(r, (size_t)n.integer, &held, &o))
    {
        return false;
    }
    value type;
    if (!o.stream || !get(r, o.v, "Type", &type) || !value_name(type, "XRef"))
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!trailer_checks(r, o.v) || !size_entries(r, o.v))
    {
        return false;
    }
    value w;
    value index;
    int64_t widths[3] = {0, 0, 0};
    if (!get(r, o.v, "W", &w) || !get(r, o.v, "Index", &index))
    {
        return false;
    }
    if (w.kind != V_ARRAY)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t wa = 0;
    for (size_t k = 0; k < 3; ++k)
    {
        value v;
        if (!element(r, w, &wa, &v))
        {
            return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
        }
        if (v.kind != V_INT || v.integer < 0 || v.integer > 8 || (k == 0 && v.integer > 1))
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        widths[k] = v.integer;
    }
    value extra;
    if (element(r, w, &wa, &extra) || r->result != LITRYN_OK)
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    const size_t row = (size_t)(widths[0] + widths[1] + widths[2]);
    unsigned char *data;
    size_t length;
    size_t capacity;
    if (row == 0)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!decode(r, &o, true, &data, &length, &capacity))
    {
        return false;
    }
    /* Subsections from /Index (default one from 0 to /Size of this section). */
    value size;
    int64_t own = 0;
    bool ok = get(r, o.v, "Size", &size) && integer_of(r, size, &own);
    size_t used = 0;
    size_t ia = 0;
    for (bool first = true; ok;)
    {
        int64_t start = 0;
        int64_t count = own;
        if (index.kind == V_ARRAY)
        {
            value a;
            value b;
            if (!element(r, index, &ia, &a))
            {
                ok = r->result == LITRYN_OK;
                break;
            }
            if (!element(r, index, &ia, &b) || a.kind != V_INT || b.kind != V_INT)
            {
                ok = refuse(r, LITRYN_PDF_MALFORMED);
                break;
            }
            start = a.integer;
            count = b.integer;
        }
        else if (index.kind != V_NULL || !first)
        {
            ok = index.kind == V_NULL || refuse(r, LITRYN_PDF_MALFORMED);
            break;
        }
        first = false;
        if (start < 0 || count < 0 || (uint64_t)count > (length - used) / row)
        {
            ok = refuse(r, LITRYN_PDF_MALFORMED);
            break;
        }
        for (int64_t k = 0; ok && k < count; ++k)
        {
            const unsigned char *f = data + used;
            used += row;
            const uint64_t t = widths[0] ? field(f, widths[0]) : 1;
            const uint64_t a = field(f + widths[0], widths[1]);
            const uint64_t b = field(f + widths[0] + widths[1], widths[2]);
            if (t == 0)
            {
                ok = set_entry(r, (uint64_t)start + (uint64_t)k, (entry){.type = 0});
            }
            else if (t == 1)
            {
                ok = b <= 65535
                         ? set_entry(r, (uint64_t)start + (uint64_t)k,
                                     (entry){.type = 1, .offset = a, .generation = (uint16_t)b})
                         : refuse(r, LITRYN_PDF_MALFORMED);
            }
            else if (t == 2)
            {
                ok = b <= UINT32_MAX
                         ? set_entry(r, (uint64_t)start + (uint64_t)k,
                                     (entry){.type = 2, .offset = a, .index = (uint32_t)b})
                         : refuse(r, LITRYN_PDF_MALFORMED);
            }
            /* Other types are references to the null object. */
        }
    }
    drop(r, data, capacity);
    if (!ok)
    {
        return false;
    }
    if (used != length)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    *trailer = o.v;
    return true;
}

/* A classic table at `offset` ("xref", subsections of 20-byte entries, "trailer" and its
 * dictionary). Free entries delete older ones, except in a hybrid file's table, whose objects in
 * object streams are listed free and found in its /XRefStm. */
static bool xref_table(reader *r, size_t offset, value *trailer, bool *hybrid)
{
    size_t at = offset;
    if (!keyword(r->bytes, lex(r->bytes, r->count, &at), "xref"))
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    const size_t table = at;
    /* First the trailer, past the subsections; then the entries, now that they are sized. */
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        at = table;
        for (;;)
        {
            size_t peek = at;
            const token t = lex(r->bytes, r->count, &peek);
            if (keyword(r->bytes, t, "trailer"))
            {
                at = peek;
                break;
            }
            const token c = lex(r->bytes, r->count, &peek);
            if (t.kind != T_INT || c.kind != T_INT || t.integer < 0 || c.integer < 0)
            {
                return refuse(r, LITRYN_PDF_MALFORMED);
            }
            /* The count's line ends; the entries start on the next. */
            while (peek < r->count && (r->bytes[peek] == 32 || r->bytes[peek] == 9))
            {
                ++peek;
            }
            if (peek < r->count && r->bytes[peek] == 13)
            {
                ++peek;
            }
            if (peek < r->count && r->bytes[peek] == 10)
            {
                ++peek;
            }
            if ((uint64_t)c.integer > (r->count - peek) / 20)
            {
                return refuse(r, LITRYN_PDF_MALFORMED);
            }
            for (int64_t k = 0; k < c.integer; ++k)
            {
                const unsigned char *e = r->bytes + peek + (size_t)k * 20;
                uint64_t off = 0;
                uint64_t gen = 0;
                bool ok = e[10] == ' ' && e[16] == ' ' && (e[17] == 'n' || e[17] == 'f') &&
                          ((e[18] == ' ' && (e[19] == 10 || e[19] == 13)) ||
                           (e[18] == 13 && e[19] == 10));
                for (size_t d = 0; ok && d < 10; ++d)
                {
                    ok = e[d] >= '0' && e[d] <= '9';
                    off = off * 10 + (uint64_t)(e[d] - '0');
                }
                for (size_t d = 11; ok && d < 16; ++d)
                {
                    ok = e[d] >= '0' && e[d] <= '9';
                    gen = gen * 10 + (uint64_t)(e[d] - '0');
                }
                if (!ok || gen > 65535)
                {
                    return refuse(r, LITRYN_PDF_MALFORMED);
                }
                if (pass == 1 && (e[17] == 'n' || !*hybrid))
                {
                    if (!set_entry(
                            r, (uint64_t)t.integer + (uint64_t)k,
                            e[17] == 'n'
                                ? (entry){.type = 1, .offset = off, .generation = (uint16_t)gen}
                                : (entry){.type = 0}))
                    {
                        return false;
                    }
                }
            }
            at = peek + (size_t)c.integer * 20;
        }
        if (pass == 0)
        {
            if (!parse(r, r->bytes, r->count, &at, trailer, 0))
            {
                return false;
            }
            value stm;
            if (trailer->kind != V_DICT || !trailer_checks(r, *trailer) ||
                !size_entries(r, *trailer) || !get(r, *trailer, "XRefStm", &stm))
            {
                return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
            }
            *hybrid = stm.kind != V_NULL;
        }
    }
    return true;
}

static bool read_offset(reader *r, value v, size_t *out)
{
    if (v.kind != V_INT || v.integer < 0 || (uint64_t)v.integer >= r->count)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    *out = (size_t)v.integer;
    return true;
}

/* Every section from startxref through /XRefStm and /Prev, newest first: the newest trailer. */
static bool sections(reader *r, value *newest)
{
    /* `startxref`, its offset and `%%EOF`, within the last kilobyte. */
    const size_t from = r->count > PDF_TAIL ? r->count - PDF_TAIL : 0;
    size_t found = SIZE_MAX;
    for (size_t k = r->count >= 9 ? r->count - 8 : 0; k-- > from;)
    {
        if (!memcmp(r->bytes + k, "startxref", 9))
        {
            found = k;
            break;
        }
    }
    if (found == SIZE_MAX)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t at = found + 9;
    const token o = lex(r->bytes, r->count, &at);
    /* %%EOF is a comment to lex, so it is found by its bytes. */
    size_t eof = o.end;
    while (eof < r->count && is_space(r->bytes[eof]))
    {
        ++eof;
    }
    if (o.kind != T_INT || r->count - eof < 5 || memcmp(r->bytes + eof, "%%EOF", 5))
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t offsets[PDF_SECTIONS];
    size_t seen = 0;
    size_t next;
    if (!read_offset(r, (value){.kind = V_INT, .integer = o.integer}, &next))
    {
        return false;
    }
    for (bool first = true;; first = false)
    {
        for (size_t k = 0; k < seen; ++k)
        {
            if (offsets[k] == next)
            {
                return refuse(r, LITRYN_PDF_MALFORMED);
            }
        }
        if (seen == PDF_SECTIONS)
        {
            return refuse(r, LITRYN_PDF_BOUND);
        }
        offsets[seen++] = next;
        size_t peek = next;
        const token t = lex(r->bytes, r->count, &peek);
        value trailer;
        bool hybrid = false;
        if (keyword(r->bytes, t, "xref"))
        {
            if (!xref_table(r, next, &trailer, &hybrid))
            {
                return false;
            }
            if (hybrid)
            {
                value stm;
                size_t stm_at;
                value inner;
                if (!get(r, trailer, "XRefStm", &stm) || !read_offset(r, stm, &stm_at))
                {
                    return false;
                }
                for (size_t k = 0; k < seen; ++k)
                {
                    if (offsets[k] == stm_at)
                    {
                        return refuse(r, LITRYN_PDF_MALFORMED);
                    }
                }
                if (seen == PDF_SECTIONS)
                {
                    return refuse(r, LITRYN_PDF_BOUND);
                }
                offsets[seen++] = stm_at;
                if (!xref_stream(r, stm_at, &inner))
                {
                    return false;
                }
            }
        }
        else if (!xref_stream(r, next, &trailer))
        {
            return false;
        }
        if (first)
        {
            *newest = trailer;
        }
        value prev;
        if (!get(r, trailer, "Prev", &prev))
        {
            return false;
        }
        if (prev.kind == V_NULL)
        {
            return true;
        }
        if (!read_offset(r, prev, &next))
        {
            return false;
        }
    }
}

/* ---- The page ------------------------------------------------------------------------------- */

/* A PDF number exactly, in billionths: at most nine decimals, magnitude below 10^9. */
static bool decimal(reader *r, value v, int64_t *out)
{
    if (v.kind != V_INT && v.kind != V_REAL)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t k = v.start;
    const bool negative = v.base[k] == '-';
    k += v.base[k] == '-' || v.base[k] == '+';
    int64_t whole = 0;
    int64_t fraction = 0;
    int64_t scale = LITRYN_PDF_UNIT;
    bool point = false;
    for (; k < v.end; ++k)
    {
        const unsigned char c = v.base[k];
        if (c == '.')
        {
            point = true;
            continue;
        }
        if (!point)
        {
            if (whole >= INT64_C(100000000))
            {
                return refuse(r, LITRYN_PDF_UNSUPPORTED);
            }
            whole = whole * 10 + (c - '0');
        }
        else if (scale > 1)
        {
            scale /= 10;
            fraction += (c - '0') * scale;
        }
        else if (c != '0')
        {
            return refuse(r, LITRYN_PDF_UNSUPPORTED);
        }
    }
    const int64_t magnitude = whole * LITRYN_PDF_UNIT + fraction;
    *out = negative ? -magnitude : magnitude;
    return true;
}

/* A rectangle: four numbers, written directly or each referenced, normalized. */
static bool rectangle(reader *r, value v, int64_t out[4])
{
    value a;
    if (!resolve(r, v, &a))
    {
        return false;
    }
    if (a.kind != V_ARRAY)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t at = 0;
    int64_t n[4];
    for (size_t k = 0; k < 4; ++k)
    {
        value e;
        if (!element(r, a, &at, &e))
        {
            return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
        }
        if (!resolve(r, e, &e) || !decimal(r, e, &n[k]))
        {
            return false;
        }
    }
    value extra;
    if (element(r, a, &at, &extra) || r->result != LITRYN_OK)
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    out[0] = n[0] < n[2] ? n[0] : n[2];
    out[1] = n[1] < n[3] ? n[1] : n[3];
    out[2] = n[0] < n[2] ? n[2] : n[0];
    out[3] = n[1] < n[3] ? n[3] : n[1];
    return true;
}

typedef struct inherited
{
    value resources, media, crop, rotate;
} inherited;

typedef struct found
{
    value page;
    inherited from;
    size_t leaves;
} found;

static bool inherit(reader *r, value node, inherited *in)
{
    static const char *const keys[4] = {"Resources", "MediaBox", "CropBox", "Rotate"};
    value *slots[4] = {&in->resources, &in->media, &in->crop, &in->rotate};
    for (size_t k = 0; k < 4; ++k)
    {
        value v;
        if (!get(r, node, keys[k], &v))
        {
            return false;
        }
        if (v.kind != V_NULL)
        {
            *slots[k] = v;
        }
    }
    return true;
}

/* The page tree from `node`: every leaf counted, each node's /Count checked against its leaves,
 * the target's dictionary and inherited attributes kept. */
static bool tree(reader *r, value ref, unsigned depth, inherited in, size_t target, found *f)
{
    if (ref.kind != V_REF || (size_t)ref.integer >= r->size)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (depth > PDF_TREE)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    if (r->visited[ref.integer])
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    r->visited[ref.integer] = true;
    object o;
    if (!load(r, (size_t)ref.integer, ref.generation, &o))
    {
        return false;
    }
    value type;
    if (o.v.kind != V_DICT || !get(r, o.v, "Type", &type))
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!inherit(r, o.v, &in))
    {
        return false;
    }
    if (value_name(type, "Page"))
    {
        if (++f->leaves == target)
        {
            f->page = o.v;
            f->from = in;
        }
        return true;
    }
    if (!value_name(type, "Pages"))
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    value kids;
    value count;
    int64_t stated;
    if (!get(r, o.v, "Kids", &kids) || !resolve(r, kids, &kids) || !get(r, o.v, "Count", &count) ||
        !integer_of(r, count, &stated))
    {
        return false;
    }
    if (kids.kind != V_ARRAY)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    const size_t before = f->leaves;
    size_t at = 0;
    value kid;
    while (element(r, kids, &at, &kid))
    {
        if (!tree(r, kid, depth + 1, in, target, f))
        {
            return false;
        }
    }
    if (r->result != LITRYN_OK)
    {
        return false;
    }
    return (stated >= 0 && (uint64_t)stated == f->leaves - before) ||
           refuse(r, LITRYN_PDF_MALFORMED);
}

/* ---- The walk ------------------------------------------------------------------------------- */

static bool reach(reader *r, value v, unsigned depth);

/* A font's program must be embedded: a Type 3 font is its own, a Type 0 font's are its
 * descendants' (reached and checked as fonts themselves), any other names a descriptor holding
 * FontFile, FontFile2 or FontFile3. */
static bool font_embedded(reader *r, value d)
{
    value subtype;
    if (!get(r, d, "Subtype", &subtype) || !resolve(r, subtype, &subtype))
    {
        return false;
    }
    if (value_name(subtype, "Type3") || value_name(subtype, "Type0"))
    {
        return true;
    }
    value descriptor;
    if (!get(r, d, "FontDescriptor", &descriptor) || !resolve(r, descriptor, &descriptor))
    {
        return false;
    }
    static const char *const files[3] = {"FontFile", "FontFile2", "FontFile3"};
    for (size_t k = 0; k < 3; ++k)
    {
        value file;
        if (!get(r, descriptor, files[k], &file) || !resolve(r, file, &file))
        {
            return false;
        }
        if (file.kind != V_NULL)
        {
            return true;
        }
    }
    return refuse(r, LITRYN_PDF_FONT);
}

/* ---- PDF/X-4 (litryn_pdf_page_pdfx) --------------------------------------------------------- */

/* A dictionary's keys X-4 forbids (ISO 15930-7): /Interpolate true, a transfer function (/TR,
 * /TR2 other than /Default); and a Type 3 font's glyph procedures marked to be read. */
static bool pdfx_dictionary(reader *r, value d)
{
    value interpolate;
    value transfer;
    value transfer2;
    value subtype;
    value procedures;
    if (!get(r, d, "Interpolate", &interpolate) || !resolve(r, interpolate, &interpolate) ||
        !get(r, d, "TR", &transfer) || !get(r, d, "TR2", &transfer2) ||
        !resolve(r, transfer2, &transfer2) || !get(r, d, "Subtype", &subtype) ||
        !get(r, d, "CharProcs", &procedures) || !resolve(r, procedures, &procedures))
    {
        return false;
    }
    if ((interpolate.kind == V_BOOL && interpolate.end - interpolate.start == 4 &&
         !memcmp(interpolate.base + interpolate.start, "true", 4)) ||
        transfer.kind != V_NULL || (transfer2.kind != V_NULL && !value_name(transfer2, "Default")))
    {
        r->x4 |= LITRYN_PDF_X_FORBIDDEN;
    }
    if (value_name(subtype, "Type3") && procedures.kind == V_DICT)
    {
        size_t at = procedures.start + 2;
        for (;;)
        {
            const token key = lex(procedures.base, procedures.end, &at);
            value glyph;
            if (key.kind != T_NAME || !parse(r, procedures.base, procedures.end, &at, &glyph, 1))
            {
                return r->result == LITRYN_OK;
            }
            if (glyph.kind == V_REF && (size_t)glyph.integer < r->size)
            {
                r->glyphs[glyph.integer] = true;
            }
        }
    }
    return true;
}

/* A resource dictionary (a page's, a form's, a tiling pattern's or a Type 3 font's): unless its
 * ColorSpace's DefaultRGB is CIE-based RGB, [/ICCBased s] with s's /N 3 or [/CalRGB d], DeviceRGB
 * painted with it is device RGB. */
static bool pdfx_scope(reader *r, value resources)
{
    value spaces;
    value space;
    if (!resolve(r, resources, &resources) || !get(r, resources, "ColorSpace", &spaces) ||
        !resolve(r, spaces, &spaces) || !get(r, spaces, "DefaultRGB", &space) ||
        !resolve(r, space, &space))
    {
        return false;
    }
    bool characterised = false;
    size_t at = 0;
    value family;
    value profile;
    if (space.kind == V_ARRAY && element(r, space, &at, &family) && resolve(r, family, &family))
    {
        if (value_name(family, "CalRGB"))
        {
            characterised = true;
        }
        else if (value_name(family, "ICCBased") && element(r, space, &at, &profile) &&
                 profile.kind == V_REF)
        {
            object o = {0};
            value n;
            if (!load(r, (size_t)profile.integer, profile.generation, &o) ||
                !get(r, o.v, "N", &n) || !resolve(r, n, &n))
            {
                return false;
            }
            characterised = o.stream && n.kind == V_INT && n.integer == 3;
        }
    }
    r->rgb_bare |= !characterised;
    return r->result == LITRYN_OK;
}

/* An ICC profile's stream: its header's version one X-4 takes (icc.h), else forbidden, and noted
 * when it is 4.3 or 4.4; unread when its filter is not read or it is too short to have a
 * version. */
static bool pdfx_profile(reader *r, const object *o)
{
    value filter;
    value parms;
    if (!get(r, o->v, "Filter", &filter) || !resolve(r, filter, &filter) ||
        !get(r, o->v, "DecodeParms", &parms) || !resolve(r, parms, &parms))
    {
        return false;
    }
    if ((filter.kind != V_NULL && !value_name(filter, "FlateDecode")) || parms.kind != V_NULL)
    {
        r->x4 |= LITRYN_PDF_X_UNREAD;
        return true;
    }
    unsigned char *decoded;
    size_t size;
    size_t capacity;
    if (!decode(r, o, false, &decoded, &size, &capacity))
    {
        return false;
    }
    if (size < 12)
    {
        r->x4 |= LITRYN_PDF_X_UNREAD;
    }
    else
    {
        const uint32_t version = (uint32_t)decoded[8] << 24 | (uint32_t)decoded[9] << 16 |
                                 (uint32_t)decoded[10] << 8 | decoded[11];
        r->x4 |= !litryn_icc_version_pdfx(version)         ? LITRYN_PDF_X_FORBIDDEN
                 : !litryn_icc_version_pdfx_newer(version) ? 0u
                 : (version >> 20 & 0xFu) == 3             ? LITRYN_PDF_X_ICC_43
                                                           : LITRYN_PDF_X_ICC_44;
    }
    drop(r, decoded, capacity);
    return true;
}

/* Content (a page's, a form's, a tiling pattern's or a glyph's) as X-4 reads it: rg and RG set
 * DeviceRGB, as /DeviceRGB does anywhere and /RGB in an inline image's dictionary; what does not
 * lex is unread. */
static void pdfx_content(reader *r, const unsigned char *b, size_t n)
{
    size_t at = 0;
    bool inline_image = false;
    for (;;)
    {
        const token t = lex(b, n, &at);
        if (t.kind == T_END)
        {
            return;
        }
        if (t.kind == T_ERROR)
        {
            r->x4 |= LITRYN_PDF_X_UNREAD;
            return;
        }
        if (keyword(b, t, "rg") || keyword(b, t, "RG") ||
            (t.kind == T_NAME && (name_is(b, t.start, t.end, "DeviceRGB") ||
                                  (inline_image && name_is(b, t.start, t.end, "RGB")))))
        {
            r->x4 |= LITRYN_PDF_X_RGB;
        }
        inline_image = keyword(b, t, "BI") || (inline_image && !keyword(b, t, "ID"));
        if (keyword(b, t, "ID"))
        {
            /* The samples run to EI between white space. */
            size_t k = at + 1;
            while (k + 2 <= n && !(is_space(b[k - 1]) && b[k] == 'E' && b[k + 1] == 'I' &&
                                   (k + 2 == n || is_space(b[k + 2]))))
            {
                ++k;
            }
            if (k + 2 > n)
            {
                r->x4 |= LITRYN_PDF_X_UNREAD;
                return;
            }
            at = k + 2;
        }
    }
}

/* A stream's content read for X-4: decoded where this reads its filter (none, or Flate alone
 * without a predictor), otherwise unread. */
static bool pdfx_stream(reader *r, value head, const unsigned char *data, size_t length)
{
    object o = {.v = head, .stream = true, .data = (size_t)(data - r->bytes), .length = length};
    value filter;
    value parms;
    if (!get(r, head, "Filter", &filter) || !resolve(r, filter, &filter) ||
        !get(r, head, "DecodeParms", &parms) || !resolve(r, parms, &parms))
    {
        return false;
    }
    if ((filter.kind != V_NULL && !value_name(filter, "FlateDecode")) || parms.kind != V_NULL)
    {
        r->x4 |= LITRYN_PDF_X_UNREAD;
        return true;
    }
    unsigned char *decoded;
    size_t size;
    size_t capacity;
    if (!decode(r, &o, false, &decoded, &size, &capacity))
    {
        return false;
    }
    pdfx_content(r, decoded, size);
    drop(r, decoded, capacity);
    return true;
}

/* One value the page reaches: a reference queues its object; a dictionary is checked (optional
 * content, the page tree, fonts) and its values reached; an array's elements reached. */
static bool reach(reader *r, value v, unsigned depth)
{
    if (depth > PDF_DEPTH)
    {
        return refuse(r, LITRYN_PDF_BOUND);
    }
    if (v.kind == V_REF)
    {
        const size_t n = (size_t)v.integer;
        if (n < r->size && r->place[n] == SIZE_MAX && r->entries[n].type != 0 &&
            r->entries[n].generation == v.generation)
        {
            r->place[n] = r->queued;
            r->queue[r->queued++] = n;
        }
        return true;
    }
    if (v.kind == V_ARRAY)
    {
        size_t at = 0;
        size_t k = 0;
        value e;
        /* X-4 reads the profile s of [/ICCBased s] for its version. */
        bool icc = false;
        while (element(r, v, &at, &e))
        {
            icc = k == 0 ? r->pdfx && value_name(e, "ICCBased") : icc;
            if (k++ == 1 && icc && e.kind == V_REF && (size_t)e.integer < r->size &&
                !r->profiles[e.integer])
            {
                r->profiles[e.integer] = true;
                object o;
                if (!load(r, (size_t)e.integer, e.generation, &o) ||
                    (o.stream && !pdfx_profile(r, &o)))
                {
                    return false;
                }
            }
            if (!reach(r, e, depth + 1))
            {
                return false;
            }
        }
        return r->result == LITRYN_OK;
    }
    if (r->pdfx && value_name(v, "DeviceRGB"))
    {
        r->x4 |= LITRYN_PDF_X_RGB;
    }
    if (v.kind != V_DICT)
    {
        return true;
    }
    value type;
    value oc;
    if (!get(r, v, "Type", &type) || !get(r, v, "OC", &oc))
    {
        return false;
    }
    value resources;
    if (r->pdfx && (!pdfx_dictionary(r, v) || !get(r, v, "Resources", &resources) ||
                    (resources.kind != V_NULL && !pdfx_scope(r, resources))))
    {
        return false;
    }
    if (oc.kind != V_NULL || value_name(type, "OCG") || value_name(type, "OCMD"))
    {
        return refuse(r, LITRYN_PDF_OPTIONAL_CONTENT);
    }
    if (value_name(type, "Page") || value_name(type, "Pages") || value_name(type, "Catalog"))
    {
        return refuse(r, LITRYN_PDF_UNSUPPORTED);
    }
    if (value_name(type, "Font") && !font_embedded(r, v))
    {
        return false;
    }
    size_t at = v.start + 2;
    for (;;)
    {
        const token key = lex(v.base, v.end, &at);
        if (key.kind != T_NAME)
        {
            return true;
        }
        value inner;
        if (!parse(r, v.base, v.end, &at, &inner, 1))
        {
            return false;
        }
        /* A transparency group blending in DeviceRGB, which no DefaultRGB characterises here. */
        value space = inner;
        if (r->pdfx && name_is(v.base, key.start, key.end, "CS") && !resolve(r, inner, &space))
        {
            return false;
        }
        if (r->pdfx && name_is(v.base, key.start, key.end, "CS") && value_name(space, "DeviceRGB"))
        {
            r->rgb_group = true;
        }
        /* An ICC profile's alternate is a fallback, not a use of its space. */
        if ((!r->pdfx || inner.kind != V_NAME ||
             !name_is(v.base, key.start, key.end, "Alternate")) &&
            !reach(r, inner, depth + 1))
        {
            return false;
        }
    }
}

/* ---- The package ---------------------------------------------------------------------------- */

/* Copies value v's bytes into the page's text with a patch for each reference inside it. */
static bool copy_part(reader *r, value v, litryn_pdf_part *out)
{
    litryn_pdf_page *p = r->page;
    *out = (litryn_pdf_part){.start = p->text_length, .first_patch = p->patch_count};
    if (v.kind == V_NULL && v.start == v.end)
    {
        return true;
    }
    const size_t length = v.end - v.start;
    if (!grow(r, (void **)&p->owned_text, &p->text_capacity, p->text_length, length, 1))
    {
        return false;
    }
    memcpy(p->owned_text + p->text_length, v.base + v.start, length);
    size_t at = v.start;
    for (;;)
    {
        const token t = lex(v.base, v.end, &at);
        if (t.kind == T_END)
        {
            break;
        }
        if (t.kind != T_INT)
        {
            continue;
        }
        size_t ahead = at;
        const token g = lex(v.base, v.end, &ahead);
        const token R = lex(v.base, v.end, &ahead);
        if (t.integer <= 0 || g.kind != T_INT || !keyword(v.base, R, "R"))
        {
            continue;
        }
        const size_t n = (size_t)t.integer;
        const bool live = n < r->size && r->entries[n].type != 0 &&
                          r->entries[n].generation == g.integer && r->place[n] != SIZE_MAX;
        if (!grow(r, (void **)&p->owned_patches, &p->patch_capacity, p->patch_count, 1,
                  sizeof(litryn_pdf_patch)))
        {
            return false;
        }
        p->owned_patches[p->patch_count++] =
            (litryn_pdf_patch){.at = p->text_length + (t.start - v.start),
                               .length = R.end - t.start,
                               .object = live ? r->place[n] : SIZE_MAX};
        at = ahead;
    }
    p->text_length += length;
    out->length = length;
    out->patch_count = p->patch_count - out->first_patch;
    return true;
}

/* The form's stream: one content stream as it is, several decoded and joined, or none. */
static bool contents(reader *r, value page, value *filter, value *parms)
{
    litryn_pdf_page *p = r->page;
    *filter = *parms = (value){.kind = V_NULL};
    value c;
    if (!get(r, page, "Contents", &c))
    {
        return false;
    }
    if (c.kind == V_REF)
    {
        object o;
        if (!load(r, (size_t)c.integer, c.generation, &o))
        {
            return false;
        }
        if (!o.stream)
        {
            c = o.v; /* An array written as its own object, or nothing. */
        }
    }
    if (c.kind == V_REF)
    {
        object o;
        value external;
        if (!load(r, (size_t)c.integer, c.generation, &o) || !get(r, o.v, "F", &external))
        {
            return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
        }
        if (external.kind != V_NULL)
        {
            return refuse(r, LITRYN_PDF_UNSUPPORTED);
        }
        if (!get(r, o.v, "Filter", filter) || !get(r, o.v, "DecodeParms", parms))
        {
            return false;
        }
        p->content = r->bytes + o.data;
        p->content_length = o.length;
        return !r->pdfx || pdfx_stream(r, o.v, p->content, o.length);
    }
    if (c.kind == V_NULL)
    {
        return true;
    }
    if (c.kind != V_ARRAY)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    size_t at = 0;
    value e;
    while (element(r, c, &at, &e))
    {
        object o;
        if (e.kind != V_REF || !load(r, (size_t)e.integer, e.generation, &o))
        {
            return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
        }
        value external;
        if (!o.stream || !get(r, o.v, "F", &external))
        {
            return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
        }
        if (external.kind != V_NULL)
        {
            return refuse(r, LITRYN_PDF_UNSUPPORTED);
        }
        unsigned char *data;
        size_t length;
        size_t capacity;
        if (!decode(r, &o, false, &data, &length, &capacity))
        {
            return false;
        }
        if (r->pdfx)
        {
            pdfx_content(r, data, length);
        }
        const bool joined = grow(r, (void **)&p->owned_content, &p->content_capacity,
                                 p->content_length, length + 1, 1);
        if (joined)
        {
            memcpy(p->owned_content + p->content_length, data, length);
            p->owned_content[p->content_length + length] = 10;
            p->content_length += length + 1;
        }
        drop(r, data, capacity);
        if (!joined)
        {
            return false;
        }
    }
    p->content = p->owned_content;
    return r->result == LITRYN_OK;
}

static bool version(reader *r, value catalog)
{
    /* The header's %PDF-M.m, or a later /Version in the catalog. */
    unsigned v = 0;
    if (r->count < 8 || r->bytes[5] < '1' || r->bytes[5] > '9' || r->bytes[6] != '.' ||
        r->bytes[7] < '0' || r->bytes[7] > '9')
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    v = (unsigned)(r->bytes[5] - '0') * 10 + (unsigned)(r->bytes[7] - '0');
    value stated;
    if (!get(r, catalog, "Version", &stated) || !resolve(r, stated, &stated))
    {
        return false;
    }
    if (stated.kind == V_NAME)
    {
        const size_t n = stated.end - stated.start;
        const unsigned char *s = stated.base + stated.start;
        if (n != 4 || s[1] < '1' || s[1] > '9' || s[2] != '.' || s[3] < '0' || s[3] > '9')
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
        const unsigned w = (unsigned)(s[1] - '0') * 10 + (unsigned)(s[3] - '0');
        v = w > v ? w : v;
    }
    r->page->version = v;
    return v <= 17 || refuse(r, LITRYN_PDF_UNSUPPORTED);
}

static bool read_page(reader *r, size_t target, litryn_pdf_box which)
{
    litryn_pdf_page *p = r->page;
    value trailer;
    if (!sections(r, &trailer))
    {
        return false;
    }
    value root;
    object catalog;
    if (!get(r, trailer, "Root", &root))
    {
        return false;
    }
    if (root.kind != V_REF || !load(r, (size_t)root.integer, root.generation, &catalog))
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    value pages;
    if (catalog.v.kind != V_DICT || !get(r, catalog.v, "Pages", &pages))
    {
        return r->result != LITRYN_OK ? false : refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!version(r, catalog.v))
    {
        return false;
    }
    if (!grab(r, r->size * sizeof(bool), (void **)&r->visited) || !r->visited)
    {
        return false;
    }
    memset(r->visited, 0, r->size * sizeof(bool));
    found f = {.page = {.kind = V_NULL}};
    const inherited none = {{.kind = V_NULL}, {.kind = V_NULL}, {.kind = V_NULL}, {.kind = V_NULL}};
    if (!tree(r, pages, 0, none, target, &f))
    {
        return false;
    }
    p->pages = f.leaves;
    p->page = target;
    if (!f.leaves)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (target > f.leaves)
    {
        return refuse(r, LITRYN_PDF_PAGE);
    }
    const value page = f.page;
    value annotations;
    value unit;
    if (!get(r, page, "Annots", &annotations) || !resolve(r, annotations, &annotations) ||
        !get(r, page, "UserUnit", &unit) || !resolve(r, unit, &unit))
    {
        return false;
    }
    if (annotations.kind == V_ARRAY)
    {
        size_t at = 0;
        value any;
        if (element(r, annotations, &at, &any))
        {
            return refuse(r, LITRYN_PDF_ANNOTATIONS);
        }
        if (r->result != LITRYN_OK)
        {
            return false;
        }
    }
    else if (annotations.kind != V_NULL)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (unit.kind != V_NULL)
    {
        int64_t u;
        if (!decimal(r, unit, &u))
        {
            return false;
        }
        if (u != LITRYN_PDF_UNIT)
        {
            return refuse(r, LITRYN_PDF_UNSUPPORTED);
        }
    }
    int64_t rotate = 0;
    if (f.from.rotate.kind != V_NULL && !integer_of(r, f.from.rotate, &rotate))
    {
        return false;
    }
    if (rotate % 90)
    {
        return refuse(r, LITRYN_PDF_UNSUPPORTED);
    }
    p->rotate = (unsigned)(((rotate % 360) + 360) % 360);
    /* The box: its own entry, else the crop box, else the media box; within the media box. */
    int64_t media[4];
    if (f.from.media.kind == V_NULL)
    {
        return refuse(r, LITRYN_PDF_MALFORMED);
    }
    if (!rectangle(r, f.from.media, media))
    {
        return false;
    }
    static const char *const names[5] = {"CropBox", "ArtBox", "TrimBox", "BleedBox", "MediaBox"};
    int64_t box[4];
    memcpy(box, media, sizeof(box));
    value own = {.kind = V_NULL};
    if (which != LITRYN_PDF_MEDIA && which != LITRYN_PDF_CROP && !get(r, page, names[which], &own))
    {
        return false;
    }
    if (own.kind == V_NULL && which != LITRYN_PDF_MEDIA)
    {
        own = f.from.crop;
    }
    if (own.kind != V_NULL && !rectangle(r, own, box))
    {
        return false;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        box[k] = box[k] > media[k] ? box[k] : media[k];
        box[k + 2] = box[k + 2] < media[k + 2] ? box[k + 2] : media[k + 2];
        if (box[k] >= box[k + 2])
        {
            return refuse(r, LITRYN_PDF_MALFORMED);
        }
    }
    memcpy(p->box, box, sizeof(box));
    const bool turned = p->rotate == 90 || p->rotate == 270;
    p->size[0] = turned ? box[3] - box[1] : box[2] - box[0];
    p->size[1] = turned ? box[2] - box[0] : box[3] - box[1];
    /* Everything the resources, group and contents reach, checked and numbered in order. */
    if (!grab(r, r->size * sizeof(size_t), (void **)&r->place) ||
        !grab(r, r->size * sizeof(size_t), (void **)&r->queue))
    {
        return false;
    }
    for (size_t k = 0; k < r->size; ++k)
    {
        r->place[k] = SIZE_MAX;
    }
    if (r->pdfx)
    {
        if (!grab(r, (r->size ? r->size : 1) * sizeof(bool), (void **)&r->glyphs) ||
            !grab(r, (r->size ? r->size : 1) * sizeof(bool), (void **)&r->profiles))
        {
            return false;
        }
        memset(r->glyphs, 0, (r->size ? r->size : 1) * sizeof(bool));
        memset(r->profiles, 0, (r->size ? r->size : 1) * sizeof(bool));
    }
    value group;
    value filter;
    value parms;
    value resources = f.from.resources;
    if (!get(r, page, "Group", &group) || !contents(r, page, &filter, &parms) ||
        (r->pdfx && !pdfx_scope(r, resources)) || !reach(r, resources, 0) || !reach(r, group, 0) ||
        !reach(r, filter, 0) || !reach(r, parms, 0))
    {
        return false;
    }
    for (size_t k = 0; k < r->queued; ++k)
    {
        const size_t n = r->queue[k];
        object o;
        if (!load(r, n, r->entries[n].generation, &o))
        {
            return false;
        }
        if (o.stream)
        {
            value external;
            if (!get(r, o.v, "F", &external))
            {
                return false;
            }
            if (external.kind != V_NULL)
            {
                return refuse(r, LITRYN_PDF_UNSUPPORTED);
            }
        }
        if (!reach(r, o.v, 0))
        {
            return false;
        }
        value subtype;
        value pattern;
        if (r->pdfx && o.stream &&
            (!get(r, o.v, "Subtype", &subtype) || !get(r, o.v, "PatternType", &pattern)))
        {
            return false;
        }
        /* X-4 reads a form's, a tiling pattern's and a Type 3 glyph's content. */
        if (r->pdfx && o.stream &&
            (value_name(subtype, "Form") || (pattern.kind == V_INT && pattern.integer == 1) ||
             r->glyphs[n]) &&
            !pdfx_stream(r, o.v, r->bytes + o.data, o.length))
        {
            return false;
        }
    }
    /* DeviceRGB that every resource dictionary's DefaultRGB characterises is not device RGB. */
    if (r->pdfx && !r->rgb_bare && !r->rgb_group)
    {
        r->x4 &= ~(unsigned)LITRYN_PDF_X_RGB;
    }
    if (!r->package)
    {
        return true;
    }
    if (!grab(r, (r->queued ? r->queued : 1) * sizeof(litryn_pdf_object),
              (void **)&p->owned_objects))
    {
        return false;
    }
    p->object_capacity = r->queued ? r->queued : 1;
    for (size_t k = 0; k < r->queued; ++k)
    {
        const size_t n = r->queue[k];
        object o;
        litryn_pdf_object *out = &p->owned_objects[k];
        *out = (litryn_pdf_object){0};
        if (!load(r, n, r->entries[n].generation, &o) || !copy_part(r, o.v, &out->head))
        {
            return false;
        }
        out->stream = o.stream;
        out->data = o.stream ? r->bytes + o.data : NULL;
        out->data_length = o.stream ? o.length : 0;
        p->object_count = k + 1;
    }
    return copy_part(r, resources, &p->resources) && copy_part(r, group, &p->group) &&
           copy_part(r, filter, &p->filter) && copy_part(r, parms, &p->parms);
}

bool litryn_pdf_signature(const unsigned char *bytes, size_t count)
{
    return bytes && count >= 5 && !memcmp(bytes, "%PDF-", 5);
}

void litryn_pdf_page_release(litryn_allocator allocator, litryn_pdf_page *page)
{
    if (!page)
    {
        return;
    }
    if (page->owned_text)
    {
        litryn_deallocate(allocator, page->owned_text, page->text_capacity, _Alignof(max_align_t));
    }
    if (page->owned_content)
    {
        litryn_deallocate(allocator, page->owned_content, page->content_capacity,
                          _Alignof(max_align_t));
    }
    if (page->owned_objects)
    {
        litryn_deallocate(allocator, page->owned_objects,
                          page->object_capacity * sizeof(litryn_pdf_object), _Alignof(max_align_t));
    }
    if (page->owned_patches)
    {
        litryn_deallocate(allocator, page->owned_patches,
                          page->patch_capacity * sizeof(litryn_pdf_patch), _Alignof(max_align_t));
    }
    *page = (litryn_pdf_page){0};
}

static litryn_result page_read(litryn_allocator allocator, const unsigned char *bytes, size_t count,
                               size_t page, litryn_pdf_box box, size_t memory_bytes, bool package,
                               unsigned *pdfx, litryn_pdf_page *out, litryn_pdf_refusal *why)
{
    if (!litryn_allocator_is_valid(allocator) || !bytes || !out || !why || page == 0 ||
        (unsigned)box > LITRYN_PDF_MEDIA)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_pdf_page){0};
    *why = LITRYN_PDF_ADMITTED;
    reader r = {.allocator = allocator,
                .bytes = bytes,
                .count = count,
                .budget = memory_bytes,
                .page = out,
                .package = package,
                .pdfx = pdfx != NULL};
    if (!litryn_pdf_signature(bytes, count))
    {
        (void)refuse(&r, LITRYN_PDF_MALFORMED);
    }
    else
    {
        (void)read_page(&r, page, box);
    }
    /* Working memory goes; the package stays when the read succeeded. */
    for (size_t i = 0; i < r.stream_count; ++i)
    {
        drop(&r, r.streams[i].data, r.streams[i].capacity);
        drop(&r, r.streams[i].pairs, r.streams[i].count * 2 * sizeof(size_t));
    }
    drop(&r, r.streams, r.stream_capacity * sizeof(packed));
    drop(&r, r.entries, r.size * sizeof(entry));
    drop(&r, r.visited, r.visited ? r.size * sizeof(bool) : 0);
    drop(&r, r.place, r.place ? r.size * sizeof(size_t) : 0);
    drop(&r, r.queue, r.queue ? r.size * sizeof(size_t) : 0);
    drop(&r, r.glyphs, r.glyphs ? (r.size ? r.size : 1) * sizeof(bool) : 0);
    drop(&r, r.profiles, r.profiles ? (r.size ? r.size : 1) * sizeof(bool) : 0);
    if (pdfx)
    {
        *pdfx = r.x4;
    }
    const size_t peak = r.peak;
    if (r.result != LITRYN_OK)
    {
        litryn_pdf_page_release(allocator, out);
        *why = r.why;
        return r.result;
    }
    if (!package)
    {
        /* Joined content streams were decoded to check their filters; none is kept. */
        litryn_pdf_page sizes = *out;
        litryn_pdf_page_release(allocator, out);
        *out = sizes;
        out->owned_content = NULL;
        out->content_capacity = 0;
        out->content = NULL;
        out->content_length = 0;
    }
    out->objects = out->owned_objects;
    out->text = out->owned_text;
    out->patches = out->owned_patches;
    out->peak_bytes = peak;
    return LITRYN_OK;
}

litryn_result litryn_pdf_page_read(litryn_allocator allocator, const unsigned char *bytes,
                                   size_t count, size_t page, litryn_pdf_box box,
                                   size_t memory_bytes, bool package, litryn_pdf_page *out,
                                   litryn_pdf_refusal *why)
{
    return page_read(allocator, bytes, count, page, box, memory_bytes, package, NULL, out, why);
}

litryn_result litryn_pdf_page_pdfx(litryn_allocator allocator, const unsigned char *bytes,
                                   size_t count, size_t page, litryn_pdf_box box,
                                   size_t memory_bytes, unsigned *flags, litryn_pdf_refusal *why)
{
    if (!flags)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *flags = 0;
    litryn_pdf_page read;
    const litryn_result r =
        page_read(allocator, bytes, count, page, box, memory_bytes, false, flags, &read, why);
    return r;
}
