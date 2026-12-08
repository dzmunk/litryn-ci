#include "source_projection.h"
#include "utf8.h"

#include <string.h>

/* Boundaries (byte + j, utf16 + j) for j < count: a run of scalars or EOLs of one byte and one
 * unit each. Plain text is a few runs, so the map is small and written once per span. */
typedef struct boundary_run
{
    size_t byte;
    size_t utf16;
    size_t count;
} boundary_run;

struct litryn_source_projection
{
    litryn_allocator allocator;
    litryn_source_projection_info info;
    unsigned char *text;
    boundary_run *map;
    size_t runs;
};

/* The runs being made: counted, and written when out is set. */
typedef struct runs_state
{
    litryn_source_projection *out;
    boundary_run open;
    size_t runs;
} runs_state;

/* Boundary (byte, utf16) after the open run's last one. */
static void boundary(runs_state *r, size_t byte, size_t utf16)
{
    if (r->open.count && byte == r->open.byte + r->open.count &&
        utf16 == r->open.utf16 + r->open.count)
    {
        ++r->open.count;
        return;
    }
    if (r->open.count && r->out)
    {
        r->out->map[r->runs - 1] = r->open;
    }
    r->open = (boundary_run){byte, utf16, 1};
    ++r->runs;
}

/* Whether a byte is a whole scalar of one byte and one unit that maps to itself. */
static bool plain(unsigned char c)
{
    return c && c < 0x80 && c != '\r';
}

/* Whether eight bytes are all plain: none has its high bit set, none is NUL or CR. */
static bool plain_word(const unsigned char *bytes)
{
    uint64_t word;
    memcpy(&word, bytes, 8);
    const uint64_t ones = UINT64_C(0x0101010101010101);
    const uint64_t highs = UINT64_C(0x8080808080808080);
    const uint64_t returns = word ^ (ones * '\r');
    return !(word & highs) && !((word - ones) & ~word & highs) &&
           !((returns - ones) & ~returns & highs);
}

/* Count and emit share strict decoding, while mapping queries are independent
 * binary searches. At most two visits per input byte, no scan per query. */
static litryn_result project(const unsigned char *bytes, size_t length,
                             litryn_source_projection *out, litryn_source_projection_info *info,
                             size_t *runs)
{
    const bool bom = length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf;
    size_t at = bom ? 3 : 0;
    size_t units = 0;
    size_t written = 0;
    size_t count = 0;
    bool seen_eol = false;
    litryn_source_eol first = LITRYN_SOURCE_EOL_LF;
    runs_state r = {.out = out};
    for (;;)
    {
        boundary(&r, at, units);
        ++count;
        if (at == length)
        {
            break;
        }
        const size_t start = at;
        if (plain(bytes[at]))
        {
            /* A span of plain bytes: one boundary each, all in the open run. */
            size_t end = at + 1;
            while (end + 8 <= length && plain_word(bytes + end))
            {
                end += 8;
            }
            while (end < length && plain(bytes[end]))
            {
                ++end;
            }
            if (!seen_eol && memchr(bytes + at, '\n', end - at))
            {
                seen_eol = true;
            }
            if (out)
            {
                memcpy(out->text + written, bytes + at, end - at);
            }
            r.open.count += end - at - 1;
            count += end - at - 1;
            units += end - at;
            written += end - at;
            at = end;
            continue;
        }
        if (bytes[at] == '\r')
        {
            litryn_source_eol eol = LITRYN_SOURCE_EOL_CR;
            ++at;
            if (at < length && bytes[at] == '\n')
            {
                ++at;
                eol = LITRYN_SOURCE_EOL_CRLF;
            }
            if (!seen_eol)
            {
                first = eol;
                seen_eol = true;
            }
            if (out)
            {
                out->text[written] = '\n';
            }
            ++written;
            ++units;
            continue;
        }
        litryn_utf8_decoder decoder = {.valid = true};
        bool complete = false;
        while (at < length && decoder.valid && !complete)
        {
            complete = litryn_utf8_decode_byte(&decoder, bytes[at++]);
        }
        if (!complete || !decoder.valid || litryn_utf8_decoded_scalar(&decoder) == 0)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        units += litryn_utf8_decoded_scalar(&decoder) > 0xffff ? 2u : 1u;
        if (out)
        {
            memcpy(out->text + written, bytes + start, at - start);
        }
        written += at - start;
    }
    if (out)
    {
        out->map[r.runs - 1] = r.open;
    }
    info->text_bytes = written;
    info->utf16_length = units;
    info->source_bytes = length;
    info->boundaries = count;
    info->bom = bom;
    info->first_eol = first;
    *runs = r.runs;
    return LITRYN_OK;
}

litryn_result litryn_source_projection_create(litryn_allocator allocator, const void *bytes,
                                              size_t length, litryn_u64 revision,
                                              size_t storage_limit, litryn_source_projection **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) || (!bytes && length) || !revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > (SIZE_MAX - sizeof(litryn_source_projection)) / 2 || length > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_projection_info info = {.revision = revision};
    size_t runs = 0;
    litryn_result r = project(bytes, length, NULL, &info, &runs);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const size_t fixed = sizeof(litryn_source_projection) + info.text_bytes + 1;
    if (runs > (SIZE_MAX - fixed) / sizeof(boundary_run))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    info.storage_bytes = fixed + runs * sizeof(boundary_run);
    info.visited_bytes = length * 2;
    if (info.storage_bytes > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    r = litryn_allocate(allocator, sizeof(litryn_source_projection),
                        _Alignof(litryn_source_projection), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_projection *p = memory;
    *p = (litryn_source_projection){.allocator = allocator, .info = info, .runs = runs};
    memory = NULL;
    r = litryn_allocate(allocator, info.text_bytes + 1, 1, &memory);
    p->text = memory;
    if (r == LITRYN_OK)
    {
        memory = NULL;
        r = litryn_allocate(allocator, runs * sizeof(boundary_run), _Alignof(boundary_run),
                            &memory);
        p->map = memory;
    }
    if (r == LITRYN_OK)
    {
        r = project(bytes, length, p, &p->info, &runs);
    }
    if (r != LITRYN_OK)
    {
        litryn_source_projection_destroy(p);
        return r;
    }
    p->text[info.text_bytes] = 0;
    p->info.text = p->text;
    *out = p;
    return LITRYN_OK;
}

void litryn_source_projection_destroy(litryn_source_projection *p)
{
    if (!p)
    {
        return;
    }
    if (p->map)
    {
        litryn_deallocate(p->allocator, p->map, p->runs * sizeof(boundary_run),
                          _Alignof(boundary_run));
    }
    litryn_deallocate(p->allocator, p->text, p->info.text_bytes + 1, 1);
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_source_projection));
}

litryn_source_projection_info litryn_source_projection_get(const litryn_source_projection *p)
{
    return p ? p->info : (litryn_source_projection_info){0};
}

static litryn_result position(const litryn_source_projection *p, litryn_u64 revision, size_t value,
                              bool to_byte, size_t *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != p->info.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    /* The last run starting at or before value holds it, or nothing does. */
    size_t lo = 0;
    size_t hi = p->runs;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const size_t key = to_byte ? p->map[mid].utf16 : p->map[mid].byte;
        if (key <= value)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    if (!lo)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const boundary_run *run = &p->map[lo - 1];
    const size_t from = to_byte ? run->utf16 : run->byte;
    if (value - from >= run->count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (to_byte ? run->byte : run->utf16) + (value - from);
    return LITRYN_OK;
}

litryn_result litryn_source_projection_to_byte(const litryn_source_projection *p,
                                               litryn_u64 revision, size_t utf16, size_t *out)
{
    return position(p, revision, utf16, true, out);
}

litryn_result litryn_source_projection_to_utf16(const litryn_source_projection *p,
                                                litryn_u64 revision, size_t byte, size_t *out)
{
    return position(p, revision, byte, false, out);
}

litryn_result litryn_source_projection_insert(litryn_allocator allocator, const void *input,
                                              size_t length, litryn_source_eol eol, size_t limit,
                                              unsigned char **out, size_t *out_length)
{
    if (!out || !out_length || (!input && length) || !litryn_allocator_is_valid(allocator) ||
        eol < LITRYN_SOURCE_EOL_LF || eol > LITRYN_SOURCE_EOL_CR)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (length > limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (!length)
    {
        *out = NULL;
        *out_length = 0;
        return LITRYN_OK;
    }
    const unsigned char *bytes = input;
    size_t size = length;
    litryn_utf8_decoder decoder = {.valid = true};
    for (size_t i = 0; i < length; ++i)
    {
        if (!bytes[i] || bytes[i] == '\r')
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        (void)litryn_utf8_decode_byte(&decoder, bytes[i]);
        if (!decoder.valid)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        if (bytes[i] == '\n' && eol == LITRYN_SOURCE_EOL_CRLF)
        {
            if (size == limit)
            {
                return LITRYN_ERROR_LIMIT;
            }
            ++size;
        }
    }
    if (decoder.have)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    void *memory = NULL;
    /* Positive input and checked growth imply positive storage. Keep the
     * successful allocation on every path reaching the write loop. */
    litryn_result r = litryn_allocate(allocator, size, 1, &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    unsigned char *result = memory;
    size_t written = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (bytes[i] == '\n' && eol != LITRYN_SOURCE_EOL_LF)
        {
            result[written++] = '\r';
            if (eol == LITRYN_SOURCE_EOL_CR)
            {
                continue;
            }
        }
        result[written++] = bytes[i];
    }
    *out = result;
    *out_length = size;
    return LITRYN_OK;
}

/* UTF-16 units of well-formed UTF-8, eight ASCII bytes at a time. */
static size_t units_of(const unsigned char *text, size_t length)
{
    size_t units = 0;
    size_t i = 0;
    for (; i + 8 <= length; i += 8)
    {
        uint64_t word;
        memcpy(&word, text + i, 8);
        if (!(word & UINT64_C(0x8080808080808080)))
        {
            units += 8;
            continue;
        }
        for (size_t k = i; k < i + 8; ++k)
        {
            units += text[k] >= 0xf0u ? 2u : (text[k] & 0xc0u) != 0x80u ? 1u : 0u;
        }
    }
    for (; i < length; ++i)
    {
        units += text[i] >= 0xf0u ? 2u : (text[i] & 0xc0u) != 0x80u ? 1u : 0u;
    }
    return units;
}

litryn_result litryn_source_projection_difference(const litryn_source_projection *before,
                                                  const litryn_source_projection *after,
                                                  litryn_source_projection_patch *out)
{
    if (!before || !after || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t a = before->info.text_bytes;
    const size_t b = after->info.text_bytes;
    if (a > SIZE_MAX / 3 || b > SIZE_MAX / 3 - a)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const unsigned char *left = before->text;
    const unsigned char *right = after->text;
    size_t prefix = 0;
    size_t visits = 0;
    /* Eight bytes at a time while they are equal; the visits count each byte compared. */
    while (prefix + 8 <= a && prefix + 8 <= b && !memcmp(left + prefix, right + prefix, 8))
    {
        visits += 16;
        prefix += 8;
    }
    while (prefix < a && prefix < b)
    {
        visits += 2;
        if (left[prefix] != right[prefix])
        {
            break;
        }
        ++prefix;
    }
    while (prefix < a && prefix && (left[prefix] & 0xc0u) == 0x80u)
    {
        ++visits;
        --prefix;
    }
    size_t suffix = 0;
    while (suffix + 8 <= a - prefix && suffix + 8 <= b - prefix &&
           !memcmp(left + a - suffix - 8, right + b - suffix - 8, 8))
    {
        visits += 16;
        suffix += 8;
    }
    while (suffix < a - prefix && suffix < b - prefix)
    {
        visits += 2;
        if (left[a - suffix - 1] != right[b - suffix - 1])
        {
            break;
        }
        ++suffix;
    }
    while (suffix && (left[a - suffix] & 0xc0u) == 0x80u)
    {
        ++visits;
        --suffix;
    }
    const size_t prefix_units = units_of(left, prefix);
    const size_t suffix_units = units_of(left + a - suffix, suffix);
    visits += prefix + suffix;
    *out = (litryn_source_projection_patch){prefix_units, before->info.utf16_length - suffix_units,
                                            after->info.utf16_length - prefix_units - suffix_units,
                                            visits};
    return LITRYN_OK;
}
