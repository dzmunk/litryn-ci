#include "source_projection.h"
#include "utf8.h"

#include <limits.h>
#include <string.h>

/* Boundaries (byte + j * bytes, utf16 + j * units) for j < count: a stretch of scalars, line
 * endings or atoms of one byte width (1 to 255) and one unit width (1 or 2) each, so a paragraph
 * of one script is one run and positions inside it are arithmetic. `packed` holds the count in
 * its low bits and the two widths above it (bytes 0 while the count is 1). */
typedef struct boundary_run
{
    size_t byte;
    size_t utf16;
    size_t packed;
} boundary_run;

#define RUN_SHIFT (sizeof(size_t) * CHAR_BIT - 9u)
#define RUN_COUNT_MAX (((size_t)1 << RUN_SHIFT) - 1u)
#define RUN_BYTES_MAX 255u

static size_t run_count(const boundary_run *run)
{
    return run->packed & RUN_COUNT_MAX;
}

static size_t run_bytes(const boundary_run *run)
{
    return (run->packed >> RUN_SHIFT) & RUN_BYTES_MAX;
}

static size_t run_units(const boundary_run *run)
{
    return (run->packed >> (RUN_SHIFT + 8u)) + 1u;
}

/* The run being made, unpacked. */
typedef struct open_run
{
    size_t byte, utf16, count, bytes, units;
} open_run;

/* An atom, one word: its first source byte in the high 40 bits, its length in the low 24. Its
 * bytes stay in the source; its unit is read from the boundary map, where it starts a boundary.
 * A run longer than ATOM_LENGTH_MAX is consecutive atoms. */
typedef uint64_t atom_record;
#define ATOM_LENGTH_BITS 24u
#define ATOM_LENGTH_MAX ((size_t)((UINT64_C(1) << ATOM_LENGTH_BITS) - 1u))
#define ATOM_SOURCE_MAX (UINT64_C(1) << 40)

static size_t atom_byte(atom_record a)
{
    return (size_t)(a >> ATOM_LENGTH_BITS);
}

static size_t atom_length(atom_record a)
{
    return (size_t)(a & ATOM_LENGTH_MAX);
}

struct litryn_source_projection
{
    litryn_allocator allocator;
    litryn_source_projection_info info;
    unsigned char *text;
    boundary_run *map;
    size_t runs;
    atom_record *atoms; /* info.atoms records; NULL with none. */
};

/* The runs being made: counted, and written when out is set. */
typedef struct runs_state
{
    litryn_source_projection *out;
    open_run open;
    size_t runs;
} runs_state;

/* What a pass counts besides the runs. */
typedef struct project_counts
{
    size_t runs, atoms, visits;
} project_counts;

static const unsigned char replacement[3] = {0xef, 0xbf, 0xbd};

/* The open run, packed into its place. */
static void flush(runs_state *r)
{
    if (r->open.count && r->out)
    {
        r->out->map[r->runs - 1] =
            (boundary_run){r->open.byte, r->open.utf16,
                           r->open.count | (r->open.bytes << RUN_SHIFT) |
                               ((r->open.count > 1 ? r->open.units - 1u : 0u) << (RUN_SHIFT + 8u))};
    }
}

/* Boundary (byte, utf16) after the open run's last one: the run's next step, the step that
 * sets its widths when it holds one boundary, or a new run. */
static void boundary(runs_state *r, size_t byte, size_t utf16)
{
    open_run *o = &r->open;
    if (o->count && o->count < RUN_COUNT_MAX)
    {
        const size_t last_byte = o->byte + (o->count - 1) * o->bytes;
        const size_t last_unit = o->utf16 + (o->count - 1) * o->units;
        const size_t bytes = byte - last_byte, units = utf16 - last_unit;
        if (o->count == 1 ? bytes >= 1 && bytes <= RUN_BYTES_MAX && units >= 1 && units <= 2
                          : bytes == o->bytes && units == o->units)
        {
            o->bytes = bytes;
            o->units = units;
            ++o->count;
            return;
        }
    }
    flush(r);
    *o = (open_run){byte, utf16, 1, 0, 1};
    ++r->runs;
}

/* `n` boundaries a byte and a unit apart after (byte, utf16), the open run's last. */
static void plain_boundaries(runs_state *r, size_t byte, size_t utf16, size_t n)
{
    if (!n)
    {
        return;
    }
    boundary(r, byte + 1, utf16 + 1);
    size_t left = n - 1;
    while (left)
    {
        open_run *o = &r->open;
        if (o->count == 1)
        {
            o->bytes = o->units = 1;
        }
        size_t take = RUN_COUNT_MAX - o->count;
        take = take < left ? take : left;
        o->count += take;
        left -= take;
        if (left)
        {
            const size_t done = n - left;
            boundary(r, byte + done + 1, utf16 + done + 1);
            --left;
        }
    }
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

/* Whether one well-formed scalar other than NUL starts at `at`: its end in *next. *reads
 * counts the bytes read. */
static bool scalar_at(const unsigned char *bytes, size_t length, size_t at, size_t *next,
                      size_t *reads)
{
    litryn_utf8_decoder decoder = {.valid = true};
    bool complete = false;
    size_t k = at;
    while (k < length && decoder.valid && !complete)
    {
        complete = litryn_utf8_decode_byte(&decoder, bytes[k++]);
    }
    *reads += k - at;
    *next = k;
    return complete && decoder.valid && litryn_utf8_decoded_scalar(&decoder) != 0;
}

/* Count and emit share strict decoding, while mapping queries are independent
 * binary searches. Two visits per input byte, and up to three more for a byte in an atom's
 * failed sequences; no scan per query. */
static void project(const unsigned char *bytes, size_t length, litryn_source_projection *out,
                    litryn_source_projection_info *info, project_counts *counts)
{
    const bool bom = length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf;
    size_t at = bom ? 3 : 0;
    size_t units = 0;
    size_t written = 0;
    size_t count = 0;
    bool seen_eol = false;
    litryn_source_eol first = LITRYN_SOURCE_EOL_LF;
    runs_state r = {.out = out};
    size_t atoms = 0, reads = 0, direct = 0;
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
            plain_boundaries(&r, at, units, end - at - 1);
            count += end - at - 1;
            direct += end - at;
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
            direct += eol == LITRYN_SOURCE_EOL_CRLF ? 2u : 1u;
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
        size_t next = at;
        if (bytes[at] && scalar_at(bytes, length, at, &next, &reads))
        {
            units += next - at == 4 ? 2u : 1u;
            if (out)
            {
                memcpy(out->text + written, bytes + start, next - start);
            }
            written += next - start;
            at = next;
            continue;
        }
        /* An atom: a NUL alone, or the invalid bytes up to the next scalar, NUL or end. */
        size_t end = at + 1;
        while (bytes[at] && end < length && end - at < ATOM_LENGTH_MAX && bytes[end] &&
               !scalar_at(bytes, length, end, &next, &reads))
        {
            ++end;
        }
        if (out)
        {
            out->atoms[atoms] = ((atom_record)at << ATOM_LENGTH_BITS) | (atom_record)(end - at);
            memcpy(out->text + written, replacement, sizeof(replacement));
        }
        ++atoms;
        written += sizeof(replacement);
        ++units;
        at = end;
    }
    if (out)
    {
        flush(&r);
    }
    info->text_bytes = written;
    info->utf16_length = units;
    info->source_bytes = length;
    info->boundaries = count;
    info->atoms = atoms;
    info->bom = bom;
    info->first_eol = first;
    counts->runs = r.runs;
    counts->atoms = atoms;
    /* The BOM, plain spans and line endings once each, and what decoding read. */
    counts->visits = (bom ? 3u : 0u) + direct + reads;
}

litryn_result litryn_source_projection_create(litryn_allocator allocator, const void *bytes,
                                              size_t length, litryn_u64 revision,
                                              size_t storage_limit, litryn_source_projection **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) || (!bytes && length) || !revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    /* The text is at most three bytes per source byte (an atom's U+FFFD for one byte). */
    if (length > (SIZE_MAX - sizeof(litryn_source_projection)) / 4 || length > storage_limit ||
        (uint64_t)length >= ATOM_SOURCE_MAX)
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_source_projection_info info = {.revision = revision};
    project_counts counts = {0};
    project(bytes, length, NULL, &info, &counts);
    const size_t fixed = sizeof(litryn_source_projection) + info.text_bytes + 1;
    if (counts.runs > (SIZE_MAX - fixed) / sizeof(boundary_run) ||
        counts.atoms >
            (SIZE_MAX - fixed - counts.runs * sizeof(boundary_run)) / sizeof(atom_record))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const size_t atom_storage = counts.atoms * sizeof(atom_record);
    info.storage_bytes = fixed + counts.runs * sizeof(boundary_run) + atom_storage;
    info.visited_bytes = 2 * counts.visits;
    if (info.storage_bytes > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_projection),
                                      _Alignof(litryn_source_projection), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_projection *p = memory;
    *p = (litryn_source_projection){.allocator = allocator, .info = info, .runs = counts.runs};
    memory = NULL;
    r = litryn_allocate(allocator, info.text_bytes + 1, 1, &memory);
    p->text = memory;
    if (r == LITRYN_OK)
    {
        memory = NULL;
        r = litryn_allocate(allocator, counts.runs * sizeof(boundary_run), _Alignof(boundary_run),
                            &memory);
        p->map = memory;
    }
    if (r == LITRYN_OK && counts.atoms)
    {
        memory = NULL;
        r = litryn_allocate(allocator, atom_storage, _Alignof(atom_record), &memory);
        p->atoms = memory;
    }
    if (r != LITRYN_OK)
    {
        litryn_source_projection_destroy(p);
        return r;
    }
    project(bytes, length, p, &p->info, &counts);
    p->info.storage_bytes = info.storage_bytes;
    p->info.visited_bytes = info.visited_bytes;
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
    if (p->atoms)
    {
        litryn_deallocate(p->allocator, p->atoms, p->info.atoms * sizeof(atom_record),
                          _Alignof(atom_record));
    }
    if (p->map)
    {
        litryn_deallocate(p->allocator, p->map, p->runs * sizeof(boundary_run),
                          _Alignof(boundary_run));
    }
    if (p->text)
    {
        litryn_deallocate(p->allocator, p->text, p->info.text_bytes + 1, 1);
    }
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
    const size_t step = to_byte ? run_units(run) : run_bytes(run);
    const size_t offset = value - from;
    /* One boundary: no width. One-byte steps: no division. */
    const size_t j = !offset ? 0 : !step ? SIZE_MAX : step == 1 ? offset : offset / step;
    if (j >= run_count(run) || (step > 1 && offset % step))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (to_byte ? run->byte : run->utf16) + j * (to_byte ? run_bytes(run) : run_units(run));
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

/* The unit of the boundary at `byte`, which an atom's start is: the run holding it, found from
 * `*run` forward or backward (a walk in order moves it a step at a time). */
static size_t unit_at(const litryn_source_projection *p, size_t byte, size_t *run)
{
    while (*run + 1 < p->runs && p->map[*run + 1].byte <= byte)
    {
        ++*run;
    }
    while (*run && p->map[*run].byte > byte)
    {
        --*run;
    }
    const boundary_run *at = &p->map[*run];
    const size_t offset = byte - at->byte;
    return at->utf16 + (offset ? offset / run_bytes(at) * run_units(at) : 0);
}

litryn_result litryn_source_projection_atom_get(const litryn_source_projection *p,
                                                litryn_u64 revision, size_t index,
                                                litryn_source_projection_atom *out)
{
    if (!p || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != p->info.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (index >= p->info.atoms)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t byte = atom_byte(p->atoms[index]);
    size_t unit = SIZE_MAX;
    const litryn_result r = position(p, revision, byte, false, &unit);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *out = (litryn_source_projection_atom){
        .utf16 = unit, .byte = byte, .length = atom_length(p->atoms[index])};
    return LITRYN_OK;
}

/* The first atom whose unit is at or after `utf16`: a binary search of the atoms, each unit
 * read from the map. */
static size_t atom_from(const litryn_source_projection *p, size_t utf16)
{
    size_t lo = 0, hi = p->info.atoms;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        size_t unit = 0;
        (void)position(p, p->info.revision, atom_byte(p->atoms[mid]), false, &unit);
        if (unit < utf16)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

litryn_result litryn_source_projection_atoms_in(const litryn_source_projection *p,
                                                litryn_u64 revision, size_t from, size_t to,
                                                size_t *first, size_t *count)
{
    if (!p || !first || !count || from > to)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != p->info.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    const size_t a = atom_from(p, from);
    *first = a;
    *count = atom_from(p, to) - a;
    return LITRYN_OK;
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

/* Whether two atoms hold the same bytes, read from their sources. */
static bool atoms_equal(const unsigned char *x_bytes, atom_record x, const unsigned char *y_bytes,
                        atom_record y)
{
    return atom_length(x) == atom_length(y) &&
           !memcmp(x_bytes + atom_byte(x), y_bytes + atom_byte(y), atom_length(x));
}

/* The text bytes holding the first `units` units of well-formed UTF-8, from its start or, with
 * `back`, from its end. */
static size_t bytes_of_units(const unsigned char *text, size_t length, size_t units, bool back)
{
    size_t at = 0;
    while (units && at < length)
    {
        size_t lead = back ? length - at - 1 : at;
        while (back && lead && (text[lead] & 0xc0u) == 0x80u)
        {
            --lead;
        }
        const size_t n = back                ? length - at - lead
                         : text[at] >= 0xf0u ? 4u
                         : text[at] >= 0xe0u ? 3u
                         : text[at] >= 0xc0u ? 2u
                                             : 1u;
        const size_t u = text[back ? lead : at] >= 0xf0u ? 2u : 1u;
        if (u > units)
        {
            break;
        }
        units -= u;
        at += n;
    }
    return at;
}

litryn_result litryn_source_projection_difference(const litryn_source_projection *before,
                                                  const void *before_bytes,
                                                  const litryn_source_projection *after,
                                                  const void *after_bytes,
                                                  litryn_source_projection_patch *out)
{
    if (!before || !after || !out || (!before_bytes && before->info.source_bytes) ||
        (!after_bytes && after->info.source_bytes))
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
    size_t prefix_units = units_of(left, prefix);
    visits += prefix;
    /* Atoms show alike: the exterior ends at the first atom, or genuine U+FFFD, whose bytes
     * differ, compared in order from each end, each atom's unit read from its map. */
    const atom_record *x = before->atoms, *y = after->atoms;
    const size_t nx = before->info.atoms, ny = after->info.atoms;
    size_t rx = 0, ry = 0;
    for (size_t i = 0; i < nx || i < ny; ++i)
    {
        const size_t ux = i < nx ? unit_at(before, atom_byte(x[i]), &rx) : SIZE_MAX;
        const size_t uy = i < ny ? unit_at(after, atom_byte(y[i]), &ry) : SIZE_MAX;
        const size_t at = ux < uy ? ux : uy;
        if (at >= prefix_units)
        {
            break;
        }
        visits += 2;
        if (ux != uy || !atoms_equal(before_bytes, x[i], after_bytes, y[i]))
        {
            prefix_units = at;
            prefix = bytes_of_units(left, a, at, false);
            visits += prefix;
            break;
        }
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
    size_t suffix_units = units_of(left + a - suffix, suffix);
    visits += suffix;
    rx = before->runs - 1;
    ry = after->runs - 1;
    for (size_t i = 0; i < nx || i < ny; ++i)
    {
        /* From the end: the units after each atom. */
        const size_t dx =
            i < nx ? before->info.utf16_length - 1 - unit_at(before, atom_byte(x[nx - 1 - i]), &rx)
                   : SIZE_MAX;
        const size_t dy =
            i < ny ? after->info.utf16_length - 1 - unit_at(after, atom_byte(y[ny - 1 - i]), &ry)
                   : SIZE_MAX;
        const size_t at = dx < dy ? dx : dy;
        if (at >= suffix_units)
        {
            break;
        }
        visits += 2;
        if (dx != dy || !atoms_equal(before_bytes, x[nx - 1 - i], after_bytes, y[ny - 1 - i]))
        {
            suffix_units = at;
            suffix = bytes_of_units(left, a, at, true);
            visits += suffix;
            break;
        }
    }
    *out = (litryn_source_projection_patch){prefix_units, before->info.utf16_length - suffix_units,
                                            after->info.utf16_length - prefix_units - suffix_units,
                                            visits};
    return LITRYN_OK;
}
