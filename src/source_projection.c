#include "source_projection.h"
#include "eight_bytes.h"
#include "utf8.h"

#include <limits.h>
#include <string.h>

/* Boundaries (byte + j * bytes, utf16 + j * units) for j < count: a stretch of scalars, line
 * endings or atoms of one byte width (1 to 255) and one unit width (1 or 2) each, so a paragraph
 * of one script is one run and positions inside it are arithmetic. `packed` holds the count in
 * its low bits and the two widths above it (bytes 0 while the count is 1). `text` is the text
 * byte of its first boundary (text_at finds any other's). */
typedef struct boundary_run
{
    size_t byte;
    size_t utf16;
    size_t text;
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
    size_t byte, utf16, text, count, bytes, units;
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
    unsigned char *owned; /* NULL when info.text reads the snapshot. */
    size_t carriage_returns;
    boundary_run *map;
    size_t runs;
    atom_record *atoms; /* info.atoms records; NULL with none. */
    size_t eol_at;      /* The first line ending's byte, SIZE_MAX with none. */
};

/* The runs being made: counted, and written when out is set. */
typedef struct runs_state
{
    litryn_source_projection *out;
    open_run open;
    size_t runs;
} runs_state;

/* A scan of source bytes from a boundary: where it stands (byte, unit, text byte, atoms tabled,
 * boundaries met), the runs it makes, what it read, and the first line ending it met. */
typedef struct scan
{
    runs_state r;
    size_t at, units, written, atoms, count, reads, direct, carriage_returns;
    size_t eol_at;
    litryn_source_eol first;
} scan;

static const unsigned char replacement[3] = {0xef, 0xbf, 0xbd};

#define TRY_PROJECTION(x) \
    do \
    { \
        const litryn_result try_ = (x); \
        if (try_ != LITRYN_OK) \
        { \
            return try_; \
        } \
    } while (0)

/* The open run, packed into its place. */
static void flush(runs_state *r)
{
    if (r->open.count && r->out)
    {
        r->out->map[r->runs - 1] =
            (boundary_run){r->open.byte, r->open.utf16, r->open.text,
                           r->open.count | (r->open.bytes << RUN_SHIFT) |
                               ((r->open.count > 1 ? r->open.units - 1u : 0u) << (RUN_SHIFT + 8u))};
    }
}

/* Whether boundary (byte, utf16) after the open run's last one is the run's next step, or the
 * step that sets its widths when it holds one boundary. */
static bool extends(const open_run *o, size_t byte, size_t utf16)
{
    if (!o->count || o->count >= RUN_COUNT_MAX)
    {
        return false;
    }
    const size_t last_byte = o->byte + (o->count - 1) * o->bytes;
    const size_t last_unit = o->utf16 + (o->count - 1) * o->units;
    const size_t bytes = byte - last_byte;
    const size_t units = utf16 - last_unit;
    return o->count == 1 ? bytes >= 1 && bytes <= RUN_BYTES_MAX && units >= 1 && units <= 2
                         : bytes == o->bytes && units == o->units;
}

/* Boundary (byte, utf16), at text byte `text`, after the open run's last one: the run's next
 * step, or a new run. */
static void boundary(runs_state *r, size_t byte, size_t utf16, size_t text)
{
    open_run *o = &r->open;
    if (extends(o, byte, utf16))
    {
        o->bytes = byte - (o->byte + (o->count - 1) * o->bytes);
        o->units = utf16 - (o->utf16 + (o->count - 1) * o->units);
        ++o->count;
        return;
    }
    flush(r);
    *o = (open_run){byte, utf16, text, 1, 0, 1};
    ++r->runs;
}

/* `n` more boundaries `bytes` and `units` apart after (byte, utf16), the open run's last, which
 * a new run starting among them finds its text byte for from `text` (a step's text width is not
 * its byte width), when one does. */
static void steps(runs_state *r, size_t byte, size_t utf16, size_t n, size_t bytes, size_t units,
                  size_t (*text)(const void *, size_t), const void *context)
{
    size_t done = 0;
    while (done < n)
    {
        open_run *o = &r->open;
        if (o->count > 1 && o->bytes == bytes && o->units == units && o->count < RUN_COUNT_MAX)
        {
            size_t take = RUN_COUNT_MAX - o->count;
            take = take < n - done ? take : n - done;
            o->count += take;
            done += take;
            continue;
        }
        const size_t at = byte + (done + 1) * bytes;
        const size_t unit = utf16 + (done + 1) * units;
        boundary(r, at, unit, extends(o, at, unit) ? 0 : text(context, at));
        ++done;
    }
}

/* A plain span's text byte: its source byte's, `context` the offset between them. */
static size_t plain_text(const void *context, size_t byte)
{
    return byte - *(const size_t *)context;
}

/* `n` boundaries a byte and a unit apart after (byte, utf16), the open run's last, its text byte
 * `text`. */
static void plain_boundaries(runs_state *r, size_t byte, size_t utf16, size_t text, size_t n)
{
    const size_t offset = byte - text;
    steps(r, byte, utf16, n, 1, 1, plain_text, &offset);
}

/* Whether a byte is a whole scalar of one byte and one unit that maps to itself. */
static bool plain(unsigned char c)
{
    return c && c < 0x80 && c != '\r';
}

/* Whether eight bytes are all plain: none has its high bit set, none is NUL or CR. */
static bool plain_word(const unsigned char *bytes)
{
    const uint64_t eight = litryn_eight_bytes(bytes);
    return !litryn_eight_high(eight) && !litryn_eight_below(eight, 1) &&
           !litryn_eight_are(eight, '\r');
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

/* Scans `bytes` from s->at, a boundary, to `length`, which is one too or the source's end:
 * each scalar, line ending and atom a boundary, written to s->r.out's text, map and atoms when it
 * is set. Count and emit share strict decoding, while mapping queries are independent binary
 * searches. Two visits per input byte, and up to three more for a byte in an atom's failed
 * sequences; no scan per query. */
static void scan_span(const unsigned char *bytes, size_t length, scan *s)
{
    litryn_source_projection *out = s->r.out;
    size_t at = s->at;
    for (;;)
    {
        boundary(&s->r, at, s->units, s->written);
        ++s->count;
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
            const unsigned char *line =
                s->eol_at == SIZE_MAX ? memchr(bytes + at, '\n', end - at) : NULL;
            if (line)
            {
                s->eol_at = (size_t)(line - bytes);
            }
            if (out && out->owned)
            {
                memcpy(out->owned + s->written, bytes + at, end - at);
            }
            plain_boundaries(&s->r, at, s->units, s->written, end - at - 1);
            s->count += end - at - 1;
            s->direct += end - at;
            s->units += end - at;
            s->written += end - at;
            at = end;
            continue;
        }
        if (bytes[at] == '\r')
        {
            ++s->carriage_returns;
            litryn_source_eol eol = LITRYN_SOURCE_EOL_CR;
            ++at;
            if (at < length && bytes[at] == '\n')
            {
                ++at;
                eol = LITRYN_SOURCE_EOL_CRLF;
            }
            s->direct += eol == LITRYN_SOURCE_EOL_CRLF ? 2u : 1u;
            if (s->eol_at == SIZE_MAX)
            {
                s->first = eol;
                s->eol_at = start;
            }
            if (out)
            {
                out->owned[s->written] = '\n';
            }
            ++s->written;
            ++s->units;
            continue;
        }
        size_t next = at;
        if (bytes[at] && scalar_at(bytes, length, at, &next, &s->reads))
        {
            s->units += next - at == 4 ? 2u : 1u;
            if (out && out->owned)
            {
                memcpy(out->owned + s->written, bytes + start, next - start);
            }
            s->written += next - start;
            at = next;
            continue;
        }
        /* An atom: a NUL alone, or the invalid bytes up to the next scalar, NUL or end. */
        size_t end = at + 1;
        while (bytes[at] && end < length && end - at < ATOM_LENGTH_MAX && bytes[end] &&
               !scalar_at(bytes, length, end, &next, &s->reads))
        {
            ++end;
        }
        if (out)
        {
            out->atoms[s->atoms] = ((atom_record)at << ATOM_LENGTH_BITS) | (atom_record)(end - at);
            memcpy(out->owned + s->written, replacement, sizeof(replacement));
        }
        ++s->atoms;
        s->written += sizeof(replacement);
        ++s->units;
        at = end;
    }
    s->at = at;
}

/* The whole source's scan. */
static scan project(const unsigned char *bytes, size_t length, litryn_source_projection *out)
{
    const bool bom = length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf;
    scan s = {.r = {.out = out}, .at = bom ? 3 : 0, .eol_at = SIZE_MAX};
    scan_span(bytes, length, &s);
    flush(&s.r);
    /* The BOM, plain spans and line endings once each, and what decoding read. */
    s.direct += bom ? 3u : 0u;
    return s;
}

/* The storage a projection of `text` bytes, `runs` runs and `atoms` atoms takes, or SIZE_MAX. */
static size_t storage_of(size_t text, size_t runs, size_t atoms)
{
    const size_t fixed = sizeof(litryn_source_projection) + text + 1;
    if (text >= SIZE_MAX - sizeof(litryn_source_projection) ||
        runs > (SIZE_MAX - fixed) / sizeof(boundary_run) ||
        atoms > (SIZE_MAX - fixed - runs * sizeof(boundary_run)) / sizeof(atom_record))
    {
        return SIZE_MAX;
    }
    return fixed + runs * sizeof(boundary_run) + atoms * sizeof(atom_record);
}

/* A projection of `text` bytes, `runs` runs and `atoms` atoms, its storage allocated and none of
 * it written. */
static litryn_result projection_allocate(litryn_allocator allocator,
                                         const litryn_source_projection_info *info, size_t runs,
                                         size_t carriage_returns, const void *snapshot,
                                         litryn_source_projection **out)
{
    void *memory = NULL;
    litryn_result r = litryn_allocate(allocator, sizeof(litryn_source_projection),
                                      _Alignof(litryn_source_projection), &memory);
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_source_projection *p = memory;
    *p = (litryn_source_projection){
        .allocator = allocator, .info = *info, .runs = runs, .eol_at = SIZE_MAX};
    p->carriage_returns = carriage_returns;
    if (snapshot && !info->atoms && !carriage_returns)
    {
        p->info.text = (const unsigned char *)snapshot + (info->bom ? 3 : 0);
    }
    else
    {
        memory = NULL;
        r = litryn_allocate(allocator, info->text_bytes + 1, 1, &memory);
        if (r == LITRYN_OK)
        {
            p->owned = memory;
            p->owned[info->text_bytes] = 0;
            p->info.text = p->owned;
        }
    }
    if (r == LITRYN_OK)
    {
        memory = NULL;
        r = litryn_allocate(allocator, runs * sizeof(boundary_run), _Alignof(boundary_run),
                            &memory);
        p->map = memory;
    }
    if (r == LITRYN_OK && info->atoms)
    {
        memory = NULL;
        r = litryn_allocate(allocator, info->atoms * sizeof(atom_record), _Alignof(atom_record),
                            &memory);
        p->atoms = memory;
    }
    if (r != LITRYN_OK)
    {
        litryn_source_projection_destroy(p);
        return r;
    }
    *out = p;
    return LITRYN_OK;
}

bool litryn_source_projection_fits(size_t length)
{
    /* The text is at most three bytes per source byte (an atom's U+FFFD for one byte). */
    return length <= (SIZE_MAX - sizeof(litryn_source_projection)) / 4 &&
           (uint64_t)length < ATOM_SOURCE_MAX;
}

static litryn_result check_input(const unsigned char *bytes, size_t length, size_t storage_limit,
                                 litryn_projection_lifetime lifetime)
{
    if (!litryn_source_projection_fits(length) || length > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    if (lifetime == LITRYN_PROJECTION_COPY ||
        (lifetime == LITRYN_PROJECTION_SNAPSHOT && bytes && !bytes[length]))
    {
        return LITRYN_OK;
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

litryn_result litryn_source_projection_create(litryn_allocator allocator, const void *bytes,
                                              size_t length, litryn_u64 revision,
                                              size_t storage_limit,
                                              litryn_projection_lifetime lifetime,
                                              litryn_source_projection **out)
{
    if (!out || !litryn_allocator_is_valid(allocator) || (!bytes && length) || !revision)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_PROJECTION(check_input(bytes, length, storage_limit, lifetime));
    const scan counted = project(bytes, length, NULL);
    const size_t storage = storage_of(counted.written, counted.r.runs, counted.atoms);
    if (storage == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (storage > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    const bool bom = length >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3);
    const litryn_source_projection_info info = {
        .revision = revision,
        .text_bytes = counted.written,
        .utf16_length = counted.units,
        .source_bytes = length,
        .boundaries = counted.count,
        .storage_bytes = storage,
        .visited_bytes = 2 * (counted.direct + counted.reads),
        .atoms = counted.atoms,
        .bom = bom,
        .first_eol = counted.eol_at == SIZE_MAX ? LITRYN_SOURCE_EOL_LF : counted.first};
    litryn_source_projection *p = NULL;
    TRY_PROJECTION(projection_allocate(allocator, &info, counted.r.runs, counted.carriage_returns,
                                       lifetime == LITRYN_PROJECTION_SNAPSHOT ? bytes : NULL, &p));
    const scan written = project(bytes, length, p);
    p->eol_at = written.eol_at;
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
    if (p->owned)
    {
        litryn_deallocate(p->allocator, p->owned, p->info.text_bytes + 1, 1);
    }
    litryn_deallocate(p->allocator, p, sizeof(*p), _Alignof(litryn_source_projection));
}

litryn_source_projection_info litryn_source_projection_get(const litryn_source_projection *p)
{
    return p ? p->info : (litryn_source_projection_info){0};
}

/* What a run starts at. */
typedef enum run_start
{
    RUN_BYTE,
    RUN_UNIT,
    RUN_TEXT
} run_start;

/* How many runs start at or before `value`, a byte, a unit or a byte of the text: the last of them
 * holds it, or nothing does. */
static size_t runs_to(const litryn_source_projection *p, size_t value, run_start of)
{
    size_t lo = 0;
    size_t hi = p->runs;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        const boundary_run *at = &p->map[mid];
        const size_t key = of == RUN_BYTE ? at->byte : of == RUN_UNIT ? at->utf16 : at->text;
        if (key <= value)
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
    const size_t runs = runs_to(p, value, to_byte ? RUN_UNIT : RUN_BYTE);
    if (!runs)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const boundary_run *run = &p->map[runs - 1];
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

/* The unit of the last boundary at or before `byte`, or, `after`, of the first at or behind it; of
 * the text's first or last where there is none. */
static size_t unit_about(const litryn_source_projection *p, size_t byte, bool after)
{
    const size_t runs = runs_to(p, byte, RUN_BYTE);
    if (!runs)
    {
        return p->map[0].utf16;
    }
    const boundary_run *run = &p->map[runs - 1];
    const size_t offset = byte - run->byte;
    size_t j = offset && run_bytes(run) ? offset / run_bytes(run) : 0;
    j = j < run_count(run) ? j : run_count(run) - 1;
    if (after && offset > j * run_bytes(run))
    {
        if (++j == run_count(run) && runs < p->runs)
        {
            return p->map[runs].utf16;
        }
        j -= j == run_count(run);
    }
    return run->utf16 + (j ? j * run_units(run) : 0);
}

litryn_result litryn_source_projection_shows(const litryn_source_projection *p, litryn_u64 revision,
                                             size_t byte, size_t length, size_t *from, size_t *to)
{
    if (!p || !from || !to || !p->runs || byte > p->info.source_bytes ||
        length > p->info.source_bytes - byte)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != p->info.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    *from = unit_about(p, byte, false);
    *to = unit_about(p, byte + length, true);
    return LITRYN_OK;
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

litryn_result litryn_source_projection_atoms(const litryn_source_projection *p, litryn_u64 revision,
                                             size_t first, size_t count,
                                             litryn_source_projection_atom *out)
{
    if (!p || (count && !out) || first > p->info.atoms || count > p->info.atoms - first)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (revision != p->info.revision)
    {
        return LITRYN_ERROR_REVISION_MISMATCH;
    }
    if (!count)
    {
        return LITRYN_OK;
    }
    /* The last run starting at or before the first atom's byte, then forward from it. */
    size_t run = runs_to(p, atom_byte(p->atoms[first]), RUN_BYTE);
    run -= run != 0;
    for (size_t i = 0; i < count; ++i)
    {
        const atom_record a = p->atoms[first + i];
        out[i] = (litryn_source_projection_atom){.utf16 = unit_at(p, atom_byte(a), &run),
                                                 .byte = atom_byte(a),
                                                 .length = atom_length(a)};
    }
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
        if (!litryn_eight_high(litryn_eight_bytes(text + i)))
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
    return x_bytes && y_bytes && atom_length(x) == atom_length(y) &&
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
    const unsigned char *left = before->info.text;
    const unsigned char *right = after->info.text;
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
    const atom_record *x = before->atoms;
    const atom_record *y = after->atoms;
    const size_t nx = before->info.atoms;
    const size_t ny = after->info.atoms;
    size_t rx = 0;
    size_t ry = 0;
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

/* The last run starting at or before `byte`. */
static size_t run_of(const litryn_source_projection *p, size_t byte)
{
    size_t lo = 0;
    size_t hi = p->runs;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (p->map[mid].byte <= byte)
        {
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return lo ? lo - 1 : 0;
}

/* The first atom starting at or after `byte`. */
static size_t atom_from(const litryn_source_projection *p, size_t byte)
{
    size_t lo = 0;
    size_t hi = p->info.atoms;
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (atom_byte(p->atoms[mid]) < byte)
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

size_t litryn_source_projection_text_units(const litryn_source_projection *p, size_t text)
{
    if (!p)
    {
        return 0;
    }
    const boundary_run *run = &p->map[runs_to(p, text, RUN_TEXT) - 1];
    const size_t offset = text - run->text;
    const size_t width = run_bytes(run); /* None while it holds one boundary. */
    if (!offset || !width)
    {
        return run->utf16;
    }
    if (width == 2 && p->carriage_returns)
    {
        /* CRLFs among its steps, a byte of the text each, are in no table. */
        return run->utf16 + units_of(p->info.text + run->text, offset);
    }
    /* Its atoms before that place, each three bytes of the text for its width. */
    const size_t first = atom_from(p, run->byte);
    size_t atoms = 0;
    size_t end = atom_from(p, run->byte + (run_count(run) - 1) * width) - first;
    while (atoms < end)
    {
        const size_t mid = atoms + (end - atoms) / 2;
        const size_t byte = atom_byte(p->atoms[first + mid]) - run->byte;
        if (byte + mid * 3 < offset + mid * width)
        {
            atoms = mid + 1;
        }
        else
        {
            end = mid;
        }
    }
    return run->utf16 + (atoms + (offset - atoms * 3) / width) * run_units(run);
}

/* Boundary `byte`'s place in `run`, which holds it. */
static size_t step_of(const boundary_run *run, size_t byte)
{
    return byte == run->byte ? 0 : (byte - run->byte) / run_bytes(run);
}

/* The text byte of boundary `byte` of `p`, made from `bytes`: its run's first and the run's bytes
 * before it, each atom among them showing three bytes for its width (a run's atoms are all its
 * width), each CRLF one (two-byte steps alone hold them). */
static size_t text_at(const litryn_source_projection *p, const unsigned char *bytes, size_t byte)
{
    const boundary_run *run = &p->map[run_of(p, byte)];
    if (byte == run->byte)
    {
        return run->text;
    }
    const size_t width = run_bytes(run);
    const size_t atoms = atom_from(p, byte) - atom_from(p, run->byte);
    size_t text = run->text + (byte - run->byte);
    text = width < 3 ? text + atoms * (3 - width) : text - atoms * (width - 3);
    for (const unsigned char *at = bytes + run->byte, *end = bytes + byte;
         width == 2 && (at = memchr(at, '\r', (size_t)(end - at))) != NULL; ++at)
    {
        --text;
    }
    return text;
}

/* The unit of boundary `byte` of `p`. */
static size_t units_at(const litryn_source_projection *p, size_t byte)
{
    const boundary_run *run = &p->map[run_of(p, byte)];
    return run->utf16 + step_of(run, byte) * run_units(run);
}

/* A projection derived from `before` (litryn_source_projection_derive): the new bytes
 * [start, new_end) are scanned again, from a boundary of both whose byte before it is a whole
 * scalar of its own (plain), to one the same, or the end; the runs, text and atoms before them are
 * the last projection's, and those after them too, moved, once the runs the scan makes meet a run
 * the last one started. */
typedef struct derivation
{
    const litryn_source_projection *before;
    const unsigned char *old, *bytes;
    size_t length;
    size_t start, old_end, new_end;
    size_t text_start, old_text_end, units_start, old_units_end;
    open_run open; /* The open run at `start`, the last of prefix_runs. */
    size_t prefix_runs, prefix_atoms, suffix_atoms;
    size_t old_between; /* The last projection's boundaries in [start, old_end]. */
} derivation;

/* A text byte past the scan's end: the last projection's, moved. */
typedef struct moved_texts
{
    const derivation *d;
    size_t text_end;
} moved_texts;

static size_t moved_text(const void *context, size_t byte)
{
    const moved_texts *m = context;
    const derivation *d = m->d;
    return text_at(d->before, d->old, byte - d->new_end + d->old_end) - d->old_text_end +
           m->text_end;
}

static open_run unpacked(const boundary_run *run, size_t count)
{
    return (open_run){run->byte,
                      run->utf16,
                      run->text,
                      count,
                      count > 1 ? run_bytes(run) : 0,
                      count > 1 ? run_units(run) : 1};
}

static void derivation_make(const litryn_source_projection *before, const unsigned char *old,
                            const unsigned char *bytes, size_t length, size_t from, size_t to,
                            size_t end, derivation *d)
{
    *d = (derivation){.before = before, .old = old, .bytes = bytes, .length = length};
    size_t start = from;
    while (start && !plain(old[start - 1]))
    {
        --start;
    }
    size_t k = end;
    while (k < length && !plain(bytes[k]))
    {
        ++k;
    }
    d->start = start;
    d->new_end = k < length ? k + 1 : length;
    d->old_end = to + (d->new_end - end);
    size_t first = 0;
    size_t first_step = 0;
    if (start)
    {
        first = run_of(before, start);
        first_step = step_of(&before->map[first], start);
    }
    if (start && !first && !first_step)
    {
        start = d->start = 0; /* The first boundary: the scan starts at the source's. */
    }
    if (start)
    {
        d->open = first_step
                      ? unpacked(&before->map[first], first_step)
                      : unpacked(&before->map[first - 1], run_count(&before->map[first - 1]));
        d->prefix_runs = first_step ? first + 1 : first;
        d->text_start = text_at(before, old, start);
        d->units_start = units_at(before, start);
        d->prefix_atoms = atom_from(before, start);
    }
    d->old_text_end = text_at(before, old, d->old_end);
    d->old_units_end = units_at(before, d->old_end);
    d->suffix_atoms = atom_from(before, d->old_end);
    const size_t last = run_of(before, d->old_end);
    d->old_between = step_of(&before->map[last], d->old_end) + 1 - first_step;
    for (size_t r = first; r < last; ++r)
    {
        d->old_between += run_count(&before->map[r]);
    }
}

/* One pass of a derivation, counting, or writing `out`. */
static scan derive_pass(const derivation *d, litryn_source_projection *out)
{
    const litryn_source_projection *b = d->before;
    const bool bom = !d->start && d->length >= 3 && !memcmp(d->bytes, "\xef\xbb\xbf", 3);
    scan s = {.r = {.out = out, .open = d->open, .runs = d->prefix_runs},
              .at = bom ? 3 : d->start,
              .units = d->units_start,
              .written = d->text_start,
              .atoms = d->prefix_atoms,
              .direct = bom ? 3 : 0,
              .eol_at = SIZE_MAX};
    if (out)
    {
        if (d->prefix_runs > 1)
        {
            memcpy(out->map, b->map, (d->prefix_runs - 1) * sizeof(boundary_run));
        }
        if (out->owned)
        {
            memcpy(out->owned, b->info.text, d->text_start);
        }
        if (d->prefix_atoms)
        {
            memcpy(out->atoms, b->atoms, d->prefix_atoms * sizeof(atom_record));
        }
    }
    scan_span(d->bytes, d->new_end, &s);
    bool met = false;
    if (d->new_end < d->length)
    {
        const moved_texts texts = {d, s.written};
        const size_t q = run_of(b, d->old_end);
        const boundary_run *run = &b->map[q];
        const size_t rest = run_count(run) - step_of(run, d->old_end) - 1;
        steps(&s.r, d->new_end, s.units, rest, run_bytes(run), run_units(run), moved_text, &texts);
        for (size_t k = q + 1; k < b->runs; ++k)
        {
            const boundary_run *next = &b->map[k];
            const size_t byte = next->byte - d->old_end + d->new_end;
            const size_t unit = next->utf16 - d->old_units_end + s.units;
            if (!extends(&s.r.open, byte, unit))
            {
                /* A run starts here as it did: the rest are the last projection's, moved. */
                flush(&s.r);
                for (size_t i = k; out && i < b->runs; ++i)
                {
                    const boundary_run *m = &b->map[i];
                    out->map[s.r.runs + i - k] = (boundary_run){
                        m->byte - d->old_end + d->new_end, m->utf16 - d->old_units_end + s.units,
                        m->text - d->old_text_end + s.written, m->packed};
                }
                s.r.runs += b->runs - k;
                s.r.open.count = 0;
                met = true;
                break;
            }
            boundary(&s.r, byte, unit, 0);
            steps(&s.r, byte, unit, run_count(next) - 1, run_bytes(next), run_units(next),
                  moved_text, &texts);
        }
    }
    if (!met)
    {
        flush(&s.r);
    }
    for (size_t i = d->suffix_atoms; out && i < b->info.atoms; ++i)
    {
        const atom_record a = b->atoms[i];
        out->atoms[s.atoms + i - d->suffix_atoms] =
            ((atom_record)(atom_byte(a) - d->old_end + d->new_end) << ATOM_LENGTH_BITS) |
            (atom_record)atom_length(a);
    }
    if (out && out->owned)
    {
        memcpy(out->owned + s.written, b->info.text + d->old_text_end,
               b->info.text_bytes - d->old_text_end);
    }
    return s;
}

/* The patch from `before` to `after`, derived (litryn_source_projection_derive): what
 * litryn_source_projection_difference finds, its comparisons starting where the derivation knows
 * the texts and atoms equal. */
static void derived_patch(const derivation *d, const litryn_source_projection *after,
                          litryn_source_projection_patch *out)
{
    const litryn_source_projection *before = d->before;
    const size_t a = before->info.text_bytes;
    const size_t b = after->info.text_bytes;
    const unsigned char *left = before->info.text;
    const unsigned char *right = after->info.text;
    size_t prefix = d->text_start;
    size_t visits = 0;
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
    size_t prefix_units = d->units_start + units_of(left + d->text_start, prefix - d->text_start);
    visits += prefix - d->text_start;
    /* The atoms before `start` are both projections', in the same units. */
    const atom_record *x = before->atoms;
    const atom_record *y = after->atoms;
    const size_t nx = before->info.atoms;
    const size_t ny = after->info.atoms;
    size_t rx = d->prefix_atoms < nx ? run_of(before, atom_byte(x[d->prefix_atoms])) : 0;
    size_t ry = d->prefix_atoms < ny ? run_of(after, atom_byte(y[d->prefix_atoms])) : 0;
    for (size_t i = d->prefix_atoms; i < nx || i < ny; ++i)
    {
        const size_t ux = i < nx ? unit_at(before, atom_byte(x[i]), &rx) : SIZE_MAX;
        const size_t uy = i < ny ? unit_at(after, atom_byte(y[i]), &ry) : SIZE_MAX;
        const size_t at = ux < uy ? ux : uy;
        if (at >= prefix_units)
        {
            break;
        }
        visits += 2;
        if (ux != uy || !atoms_equal(d->old, x[i], d->bytes, y[i]))
        {
            prefix_units = at;
            prefix = d->text_start + bytes_of_units(left + d->text_start, a - d->text_start,
                                                    at - d->units_start, false);
            visits += prefix - d->text_start;
            break;
        }
    }
    /* The texts after old_text_end and its place in the new text are equal. */
    const size_t equal = a - d->old_text_end;
    size_t suffix = equal < a - prefix ? equal : a - prefix;
    suffix = suffix < b - prefix ? suffix : b - prefix;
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
    /* Units from old_text_end to the end, and to or from the suffix's start. */
    const size_t tail = before->info.utf16_length - d->old_units_end;
    const size_t from = a - suffix;
    size_t suffix_units = from >= d->old_text_end
                              ? tail - units_of(left + d->old_text_end, from - d->old_text_end)
                              : tail + units_of(left + from, d->old_text_end - from);
    visits += from >= d->old_text_end ? from - d->old_text_end : d->old_text_end - from;
    /* The atoms after old_end are both projections', as far from the end. */
    const size_t kept = nx - d->suffix_atoms;
    rx = kept < nx ? run_of(before, atom_byte(x[nx - 1 - kept])) : 0;
    ry = kept < ny ? run_of(after, atom_byte(y[ny - 1 - kept])) : 0;
    for (size_t i = kept; i < nx || i < ny; ++i)
    {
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
        if (dx != dy || !atoms_equal(d->old, x[nx - 1 - i], d->bytes, y[ny - 1 - i]))
        {
            suffix_units = at;
            const size_t back = bytes_of_units(left, d->old_text_end, at - tail, true);
            visits += back;
            break;
        }
    }
    *out = (litryn_source_projection_patch){prefix_units, before->info.utf16_length - suffix_units,
                                            after->info.utf16_length - prefix_units - suffix_units,
                                            visits};
}

litryn_result litryn_source_projection_derive(
    litryn_allocator allocator, const litryn_source_projection *before, const void *before_bytes,
    const void *bytes, size_t length, size_t from, size_t to, size_t end, litryn_u64 revision,
    size_t storage_limit, litryn_projection_lifetime lifetime, litryn_source_projection **out,
    litryn_source_projection_patch *patch)
{
    const size_t old = before ? before->info.source_bytes : 0;
    if (!out || !patch || !before || !litryn_allocator_is_valid(allocator) ||
        (!before_bytes && old) || (!bytes && length) || !revision || from > to || to > old ||
        from > end || end > length || old - to != length - end)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    TRY_PROJECTION(check_input(bytes, length, storage_limit, lifetime));
    derivation d;
    derivation_make(before, before_bytes, bytes, length, from, to, end, &d);
    const scan counted = derive_pass(&d, NULL);
    /* Only the rescanned span can change the CR count. LF-only documents never
     * need to inspect the discarded bytes. */
    size_t carriage_returns = before->carriage_returns;
    size_t checked = 0;
    for (size_t i = d.start; carriage_returns && i < d.old_end; ++i)
    {
        ++checked;
        carriage_returns -= ((const unsigned char *)before_bytes)[i] == '\r';
    }
    carriage_returns += counted.carriage_returns;
    const size_t text_bytes = counted.written + (before->info.text_bytes - d.old_text_end);
    const size_t atoms = counted.atoms + (before->info.atoms - d.suffix_atoms);
    const size_t storage = storage_of(text_bytes, counted.r.runs, atoms);
    if (storage == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (storage > storage_limit)
    {
        return LITRYN_ERROR_LIMIT;
    }
    /* The first line ending: before the scan, met by it, after it moved, or else found after. */
    size_t eol_at = before->eol_at;
    litryn_source_eol first = before->info.first_eol;
    if (eol_at >= d.start && counted.eol_at != SIZE_MAX)
    {
        eol_at = counted.eol_at;
        first = counted.first;
    }
    else if (eol_at >= d.start && eol_at != SIZE_MAX && eol_at >= d.old_end)
    {
        eol_at = eol_at - d.old_end + d.new_end;
    }
    else if (eol_at != SIZE_MAX && eol_at >= d.start)
    {
        const unsigned char *b = bytes;
        eol_at = SIZE_MAX;
        first = LITRYN_SOURCE_EOL_LF;
        for (size_t i = d.new_end; i < length; ++i)
        {
            ++checked;
            if (b[i] == '\n' || b[i] == '\r')
            {
                eol_at = i;
                first = b[i] == '\n'                         ? LITRYN_SOURCE_EOL_LF
                        : i + 1 < length && b[i + 1] == '\n' ? LITRYN_SOURCE_EOL_CRLF
                                                             : LITRYN_SOURCE_EOL_CR;
                break;
            }
        }
    }
    const litryn_source_projection_info info = {
        .revision = revision,
        .text_bytes = text_bytes,
        .utf16_length = counted.units + (before->info.utf16_length - d.old_units_end),
        .source_bytes = length,
        .boundaries = before->info.boundaries - d.old_between + counted.count,
        .storage_bytes = storage,
        .visited_bytes = checked + 2 * (counted.direct + counted.reads),
        .atoms = atoms,
        .bom = d.start ? before->info.bom : length >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3),
        .first_eol = first};
    litryn_source_projection *p = NULL;
    TRY_PROJECTION(projection_allocate(allocator, &info, counted.r.runs, carriage_returns,
                                       lifetime == LITRYN_PROJECTION_SNAPSHOT ? bytes : NULL, &p));
    (void)derive_pass(&d, p);
    if (p->owned)
    {
        p->info.copied_bytes = d.text_start + (before->info.text_bytes - d.old_text_end);
    }
    p->eol_at = eol_at;
    derived_patch(&d, p, patch);
    *out = p;
    return LITRYN_OK;
}

bool litryn_source_projection_equal(const litryn_source_projection *a,
                                    const litryn_source_projection *b)
{
    const litryn_source_projection_info x = a->info;
    const litryn_source_projection_info y = b->info;
    return x.revision == y.revision && x.text_bytes == y.text_bytes &&
           x.utf16_length == y.utf16_length && x.source_bytes == y.source_bytes &&
           x.boundaries == y.boundaries && x.storage_bytes == y.storage_bytes &&
           x.atoms == y.atoms && x.bom == y.bom && x.first_eol == y.first_eol &&
           a->eol_at == b->eol_at && a->runs == b->runs &&
           a->carriage_returns == b->carriage_returns &&
           !memcmp(x.text, y.text, x.text_bytes + 1) &&
           !memcmp(a->map, b->map, a->runs * sizeof(boundary_run)) &&
           (!x.atoms || !memcmp(a->atoms, b->atoms, x.atoms * sizeof(atom_record)));
}
