#include "evaluated_html.h"
#include "evaluated_assets.h"
#include "problem_text.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct writer
{
    litryn_vector bytes;
    litryn_i64 shift; /* What a retained story's source origins moved by. */
    size_t cap, skipped;
    bool skip;
    litryn_result status;
    litryn_vector *units;  /* Optional [start, end) output ranges of reusable snapshot units. */
    litryn_vector *pieces; /* Optional litryn_section_piece: external bytes, not copied. */
    size_t external;       /* Their bytes so far: logical offsets count them. */
    /* Optional (a complete output with pieces): filled buffers, each then a piece, so the buffer
     * is never grown. The buffer then holds only bytes after every piece. */
    litryn_vector *held;
    /* Optional, sections with pieces: the last segments a run of referred units is taken as. */
    const litryn_section_runs *runs;
} writer;

/* Where the next byte stands in the output, counting bytes held outside the buffer. */
static size_t at(const writer *w)
{
    return w->bytes.length + w->external;
}

/* Appends one piece, or `count` offsets: in place while the vector has room, as it mostly has
 * (a reply lists a piece and two offsets for each of its tens of thousands of units). */
static void piece_push(writer *w, litryn_vector *pieces, const litryn_section_piece *piece)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (pieces->length < pieces->capacity)
    {
        ((litryn_section_piece *)pieces->data)[pieces->length++] = *piece;
        return;
    }
    w->status = litryn_vector_append(pieces, piece, 1);
}

static void offsets_push(writer *w, litryn_vector *offsets, const size_t *values, size_t count)
{
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (count <= offsets->capacity - offsets->length)
    {
        size_t *to = (size_t *)offsets->data + offsets->length;
        for (size_t k = 0; k < count; ++k)
        {
            to[k] = values[k];
        }
        offsets->length += count;
        return;
    }
    w->status = litryn_vector_append(offsets, values, count);
}

/* With held: the buffer's bytes become a piece of their own, and the buffer starts empty. */
static void flush_block(writer *w)
{
    if (w->status != LITRYN_OK || !w->bytes.length)
    {
        return;
    }
    /* Kept as it is: a buffer handed on before it filled (at a piece) keeps its room, which is
     * at most a block's, rather than copying its bytes to shed it. */
    w->status = litryn_vector_append(w->held, &w->bytes, 1);
    if (w->status != LITRYN_OK)
    {
        return;
    }
    const litryn_section_piece piece = {
        .at = w->external, .length = w->bytes.length, .bytes = w->bytes.data};
    const litryn_allocator allocator = w->bytes.allocator;
    w->external += w->bytes.length;
    w->bytes = (litryn_vector){0};
    w->status = litryn_vector_init(&w->bytes, allocator, 1, 1);
    piece_push(w, w->pieces, &piece);
}

static void append(writer *w, const void *s, size_t n)
{
    /* Most appends are a few bytes into reserved room: copied in place, not through a vector call
     * (the snapshot's millions of small tokens cost half a second at 440 pages that way). */
    if (w->status == LITRYN_OK && !w->skip && n <= w->bytes.capacity - w->bytes.length &&
        n <= w->cap - at(w) - w->skipped)
    {
        if (n)
        {
            memcpy((unsigned char *)w->bytes.data + w->bytes.length, s, n);
            w->bytes.length += n;
        }
        return;
    }
    if (w->status != LITRYN_OK)
    {
        return;
    }
    if (n > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    if (w->skip)
    {
        w->skipped += n;
        return;
    }
    /* With held, a full buffer is handed on and the next is a quarter of the output so far (from
     * 64 KiB, to 4 MiB): no byte is copied again, and only the last buffer has room to spare. */
    if (w->held && n > w->bytes.capacity - w->bytes.length)
    {
        const size_t quarter = at(w) / 4 < 4194304 ? at(w) / 4 : 4194304;
        const size_t room = quarter > 65536 ? quarter : 65536;
        flush_block(w);
        if (w->status == LITRYN_OK)
        {
            w->status = litryn_vector_reserve_exact(&w->bytes, n > room ? n : room);
        }
        if (w->status != LITRYN_OK)
        {
            return;
        }
    }
    /* Grow by half rather than double: the output is the publication's largest buffer, and a
     * doubled one would hold up to twice the document at its peak. */
    if (n > w->bytes.capacity - w->bytes.length)
    {
        const size_t need = w->bytes.length + n;
        const size_t half = w->bytes.capacity / 2;
        const size_t grown =
            w->bytes.capacity > SIZE_MAX - half ? SIZE_MAX : w->bytes.capacity + half;
        w->status = litryn_vector_reserve_exact(&w->bytes,
                                                need > grown ? (need > 4096 ? need : 4096) : grown);
        if (w->status != LITRYN_OK)
        {
            return;
        }
    }
    w->status = litryn_vector_append(&w->bytes, s, n);
}

static void raw(writer *w, const char *s)
{
    append(w, s, strlen(s));
}

/* With held: length bytes at bytes, which outlive the output, stand here as a piece (the base64
 * of base64 bytes at bytes when that is nonzero, length its encoded length). */
static void refer(writer *w, const unsigned char *bytes, size_t length, size_t base64)
{
    if (w->status != LITRYN_OK || !length)
    {
        return;
    }
    if (length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    flush_block(w);
    if (w->status == LITRYN_OK)
    {
        const litryn_section_piece piece = {
            .at = at(w), .length = length, .bytes = bytes, .base64 = base64};
        piece_push(w, w->pieces, &piece);
        w->external += length;
    }
}

litryn_result litryn_section_unit_create(litryn_allocator a, const unsigned char *bytes,
                                         size_t length, litryn_section_unit **out)
{
    litryn_section_unit *u = NULL;
    litryn_result made = litryn_allocate(a, sizeof(*u), _Alignof(litryn_section_unit), (void **)&u);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *u = (litryn_section_unit){.allocator = a, .references = 1, .length = length};
    made = litryn_section_unit_restore(u, bytes, length);
    if (made != LITRYN_OK)
    {
        litryn_deallocate(a, u, sizeof(*u), _Alignof(litryn_section_unit));
        return made;
    }
    *out = u;
    return LITRYN_OK;
}

litryn_result litryn_section_unit_create_released(litryn_allocator a, size_t length,
                                                  litryn_section_unit **out)
{
    litryn_section_unit *u = NULL;
    const litryn_result made =
        litryn_allocate(a, sizeof(*u), _Alignof(litryn_section_unit), (void **)&u);
    if (made == LITRYN_OK)
    {
        *u = (litryn_section_unit){.allocator = a, .references = 1, .length = length};
        *out = u;
    }
    return made;
}

litryn_result litryn_section_unit_restore(litryn_section_unit *u, const unsigned char *bytes,
                                          size_t length)
{
    if (u->bytes || length != u->length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (!length) /* None is no storage: an empty unit's bytes are a place holding none. */
    {
        static const unsigned char none[1];
        u->bytes = (unsigned char *)none;
        return LITRYN_OK;
    }
    void *storage = NULL;
    const litryn_result made = litryn_allocate(u->allocator, length, 1, &storage);
    if (made == LITRYN_OK)
    {
        memcpy(storage, bytes, length);
        u->bytes = storage;
    }
    return made;
}

void litryn_section_unit_release(litryn_section_unit *u)
{
    if (u && u->bytes && u->length)
    {
        litryn_deallocate(u->allocator, u->bytes, u->length, 1);
        u->bytes = NULL;
    }
}

void litryn_section_unit_hold(litryn_section_unit *u)
{
    ++u->references;
}

void litryn_section_unit_drop(litryn_section_unit *u)
{
    if (u && !--u->references)
    {
        litryn_section_unit_release(u);
        litryn_deallocate(u->allocator, u, sizeof(*u), _Alignof(litryn_section_unit));
    }
}

litryn_u64 litryn_section_segment_hash(const litryn_section_entry *entries, size_t count,
                                       const unsigned char *bytes)
{
    litryn_u64 h = 0;
    for (size_t k = 0; k < count; ++k)
    {
        h = litryn_section_entry_hash(h, &entries[k], bytes);
    }
    return litryn_section_hash_mix(h, count);
}

litryn_result litryn_section_segment_create(litryn_allocator a, const litryn_section_entry *entries,
                                            size_t count, const unsigned char *bytes, size_t own,
                                            litryn_section_segment **out)
{
    if (count > (SIZE_MAX - sizeof(litryn_section_segment)) / sizeof(litryn_section_entry) ||
        own > SIZE_MAX - sizeof(litryn_section_segment) - count * sizeof(litryn_section_entry))
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    size_t length = 0;
    for (size_t k = 0; k < count; ++k)
    {
        const litryn_section_entry *e = &entries[k];
        const size_t room = e->unit ? e->unit->length : own;
        if (e->offset > room || e->length > room - e->offset || e->length > SIZE_MAX - length)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        length += e->length;
    }
    const size_t size = sizeof(litryn_section_segment) + count * sizeof(litryn_section_entry) + own;
    litryn_section_segment *s = NULL;
    const litryn_result made =
        litryn_allocate(a, size, _Alignof(litryn_section_segment), (void **)&s);
    if (made != LITRYN_OK)
    {
        return made;
    }
    *s = (litryn_section_segment){.allocator = a,
                                  .references = 1,
                                  .count = count,
                                  .length = length,
                                  .own = own,
                                  .hash = litryn_section_segment_hash(entries, count, bytes)};
    if (count)
    {
        memcpy(s->entries, entries, count * sizeof(*entries));
    }
    if (own)
    {
        memcpy(s->entries + count, bytes, own);
    }
    for (size_t k = 0; k < count; ++k)
    {
        if (entries[k].unit)
        {
            litryn_section_unit_hold(entries[k].unit);
        }
    }
    *out = s;
    return LITRYN_OK;
}

void litryn_section_segment_hold(litryn_section_segment *s)
{
    ++s->references;
}

void litryn_section_segment_drop(litryn_section_segment *s)
{
    if (!s || --s->references)
    {
        return;
    }
    for (size_t k = 0; k < s->count; ++k)
    {
        litryn_section_unit_drop(s->entries[k].unit);
    }
    litryn_deallocate(s->allocator, s,
                      sizeof(litryn_section_segment) + s->count * sizeof(litryn_section_entry) +
                          s->own,
                      _Alignof(litryn_section_segment));
}

/* Sections: a unit's bytes, which outlive the output, stand here as a piece of `kind` the output
 * holds a reference for, instead of a copy. */
static void refer_unit(writer *w, litryn_section_unit *u, unsigned kind)
{
    if (w->status != LITRYN_OK || w->skip || !u->length)
    {
        return;
    }
    if (u->length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    const litryn_section_piece piece = {.at = at(w),
                                        .length = u->length,
                                        .bytes = litryn_section_unit_bytes(u),
                                        .kind = kind,
                                        .held = u};
    piece_push(w, w->pieces, &piece);
    w->external += u->length;
}

static void unit_begin(writer *w);
static void unit_end(writer *w);

/* The last segment whose units are known[0], known[1], ... in order, at most count of them, or
 * NULL. */
static litryn_section_segment *run_find(const writer *w, litryn_section_unit *const *known,
                                        size_t count)
{
    const litryn_section_runs *runs = w->runs;
    if (!runs || !count || !known[0] || w->status != LITRYN_OK || w->skip)
    {
        return NULL;
    }
    for (size_t at = litryn_section_run_slot(known[0], runs->slots); runs->table[at];
         at = (at + 1) & (runs->slots - 1))
    {
        litryn_section_segment *s = runs->segments[runs->table[at] - 1];
        if (s->entries[0].unit != known[0] || s->count > count)
        {
            continue;
        }
        size_t k = 1;
        while (k < s->count && s->entries[k].unit == known[k])
        {
            ++k;
        }
        if (k == s->count)
        {
            return s;
        }
    }
    return NULL;
}

/* Sections: units that are segment s's in order stand here as one piece of no bytes, a unit
 * range of the output's, each unit's [start, end) pushed to ranges when given. */
static void run_write(writer *w, litryn_section_segment *s, litryn_vector *ranges)
{
    if (s->length > w->cap - at(w) - w->skipped)
    {
        w->status = LITRYN_ERROR_LIMIT;
        return;
    }
    unit_begin(w);
    const litryn_section_piece piece = {
        .at = at(w), .length = s->length, .kind = LITRYN_SECTION_RUN_PIECE, .segment = s};
    piece_push(w, w->pieces, &piece);
    size_t here = at(w);
    for (size_t k = 0; ranges && k < s->count; ++k)
    {
        const size_t range[2] = {here, here + s->entries[k].length};
        offsets_push(w, ranges, range, 2);
        here = range[1];
    }
    w->external += s->length;
    unit_end(w);
}

/* A unit of a story's write as litryn_snapshot_written keeps it: the unit (NULL: never referred
 * to) and its values, [first, first + count) of the record's values of its kind. */
typedef struct written_unit
{
    litryn_section_unit *unit;
    size_t first, count;
} written_unit;

/* A chunk's bindings as written, each base less the chunk before's: a sign and a magnitude, so
 * equal values write equal bytes. No padding: values compare as bytes. */
typedef struct binding_value
{
    litryn_u64 magnitude[4];
    litryn_u64 negative; /* Bit k: value k is negative. */
} binding_value;

/* An edit target as written: its start less the target before's end (a sign and a magnitude),
 * its length and its authority (TARGET_STORY, _HEADER, _FOOTER; a forwarded input's unit is never
 * kept). No padding. */
typedef struct target_value
{
    litryn_u64 start, negative, length, kind;
} target_value;

enum
{
    TARGET_STORY = 1,
    TARGET_HEADER,
    TARGET_FOOTER,
    TARGET_FORWARD
};

struct litryn_snapshot_written
{
    litryn_allocator allocator;
    size_t references;
    bool failed; /* While being made: something could not be kept, so nothing will be. */
    litryn_vector bindings, binding_values, targets, target_values;
};

static void written_units_drop(litryn_vector *units)
{
    const written_unit *u = units->data;
    for (size_t i = 0; i < units->length; ++i)
    {
        litryn_section_unit_drop(u[i].unit);
    }
    litryn_vector_destroy(units);
}

void litryn_snapshot_written_hold(litryn_snapshot_written *s)
{
    ++s->references;
}

void litryn_snapshot_written_drop(litryn_snapshot_written *s)
{
    if (s && !--s->references)
    {
        written_units_drop(&s->bindings);
        written_units_drop(&s->targets);
        litryn_vector_destroy(&s->binding_values);
        litryn_vector_destroy(&s->target_values);
        litryn_deallocate(s->allocator, s, sizeof(*s), _Alignof(litryn_snapshot_written));
    }
}

static litryn_result written_create(litryn_allocator a, litryn_snapshot_written **out)
{
    litryn_snapshot_written *s = NULL;
    litryn_result r =
        litryn_allocate(a, sizeof(*s), _Alignof(litryn_snapshot_written), (void **)&s);
    if (r != LITRYN_OK)
    {
        return r;
    }
    *s = (litryn_snapshot_written){.allocator = a, .references = 1};
    r = litryn_vector_init(&s->bindings, a, sizeof(written_unit), _Alignof(written_unit));
    r = r == LITRYN_OK ? litryn_vector_init(&s->binding_values, a, sizeof(binding_value),
                                            _Alignof(binding_value))
                       : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&s->targets, a, sizeof(written_unit), _Alignof(written_unit))
            : r;
    r = r == LITRYN_OK
            ? litryn_vector_init(&s->target_values, a, sizeof(target_value), _Alignof(target_value))
            : r;
    if (r != LITRYN_OK)
    {
        litryn_snapshot_written_drop(s);
        return r;
    }
    *out = s;
    return LITRYN_OK;
}

/* The unit of last's `units` that unit k of this write's n would be, when its values (count of
 * them at `values`) are that unit's: the unit as many from the start, then as many from the end,
 * so an edit's units between leave the others found. NULL: none. */
static litryn_section_unit *written_find(const litryn_vector *units, const litryn_vector *values,
                                         size_t k, size_t n, const void *now, size_t count)
{
    const written_unit *u = units->data;
    const size_t m = units->length;
    const size_t candidates[2] = {k < m ? k : SIZE_MAX, n - k <= m ? m - (n - k) : SIZE_MAX};
    for (size_t c = 0; c < 2; ++c)
    {
        const size_t j = candidates[c];
        if (j == SIZE_MAX || !u[j].unit || u[j].count != count)
        {
            continue;
        }
        const unsigned char *was = (const unsigned char *)values->data;
        if (!count ||
            !memcmp(was + u[j].first * values->element_size, now, count * values->element_size))
        {
            return u[j].unit;
        }
    }
    return NULL;
}

/* Decimal digits of n before s + 22, returning where they begin; no formatted print, since
 * these run for every record of a publication. */
static char *digits(char s[22], litryn_u64 n)
{
    char *p = s + 22;
    do
    {
        *--p = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    return p;
}

static void number(writer *w, size_t n)
{
    char s[22];
    const char *p = digits(s, n);
    append(w, p, (size_t)(s + 22 - p));
}

static void integer(writer *w, litryn_u64 n)
{
    char s[22];
    const char *p = digits(s, n);
    raw(w, "\"");
    append(w, p, (size_t)(s + 22 - p));
    raw(w, "\"");
}

static void index_value(writer *w, size_t n)
{
    if (n == SIZE_MAX)
    {
        raw(w, "null");
    }
    else
    {
        number(w, n);
    }
}

static void hex(writer *w, const unsigned char *p, size_t n)
{
    raw(w, "\"");
    static const char digits[] = "0123456789abcdef";
    char block[512];
    size_t used = 0;
    for (size_t i = 0; i < n; ++i)
    {
        block[used++] = digits[p[i] >> 4];
        block[used++] = digits[p[i] & 15u];
        if (used == sizeof(block))
        {
            append(w, block, used);
            used = 0;
        }
    }
    append(w, block, used);
    raw(w, "\"");
}

/* Base64 streamed across the packet's units: up to two bytes wait for the next unit. */
typedef struct base64_writer
{
    writer *output;
    unsigned char pending[3];
    size_t count;
} base64_writer;

static void base64_group(char *out, const unsigned char *b)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned value = ((unsigned)b[0] << 16) | ((unsigned)b[1] << 8) | b[2];
    out[0] = alphabet[value >> 18 & 63u];
    out[1] = alphabet[value >> 12 & 63u];
    out[2] = alphabet[value >> 6 & 63u];
    out[3] = alphabet[value & 63u];
}

static void base64_feed(base64_writer *p, const unsigned char *bytes, size_t length)
{
    char text[512];
    size_t used = 0;
    size_t i = 0;
    while (p->count && p->count < 3 && i < length)
    {
        p->pending[p->count++] = bytes[i++];
    }
    if (p->count == 3)
    {
        base64_group(text, p->pending);
        used = 4;
        p->count = 0;
    }
    for (; length - i >= 3; i += 3)
    {
        if (used == sizeof(text))
        {
            append(p->output, text, used);
            used = 0;
        }
        base64_group(text + used, bytes + i);
        used += 4;
    }
    append(p->output, text, used);
    while (i < length)
    {
        p->pending[p->count++] = bytes[i++];
    }
}

static void base64_finish(base64_writer *p)
{
    if (!p->count)
    {
        return;
    }
    const size_t pending = p->count;
    while (p->count < 3)
    {
        p->pending[p->count++] = 0;
    }
    char text[4];
    base64_group(text, p->pending);
    text[3] = '=';
    if (pending == 1)
    {
        text[2] = '=';
    }
    append(p->output, text, 4);
    p->count = 0;
}

/* The packet's raw bytes, unit by unit: a kept unit's retained bytes (in binary output referred
 * to when the writer collects pieces), every other unit's from the packet. Base64 in a complete
 * page; in binary output `ends` receives the end of each unit relative to the packet's start. */
static void packet_text(writer *w, const litryn_native_html_parts *native, bool binary,
                        litryn_vector *ends)
{
    const unsigned char *bytes = native->packet;
    const size_t length = native->packet_length;
    if (!binary)
    {
        raw(w, "\"");
    }
    if (!binary && w->held && !native->packet_reuse)
    {
        /* The packet itself, written out as its base64 (4 characters a 3 bytes, padded). */
        if (length > SIZE_MAX / 4 * 3 - 2)
        {
            w->status = LITRYN_ERROR_LIMIT;
            return;
        }
        refer(w, bytes, (length + 2) / 3 * 4, length);
        raw(w, "\"");
        return;
    }
    base64_writer b = {.output = w};
    const size_t start = at(w);
    const size_t units = native->packet_ends ? native->packet_end_count : 1;
    size_t i = 0;
    size_t absent = 0; /* Bytes of units the packet leaves out before i: i - absent is in bytes. */
    const size_t pages = native->page_span_count / 2;
    const size_t *first = native->held_groups && binary && w->pieces && !w->skip &&
                                  native->packet_reuse && native->packet_ends
                              ? native->packet_page_first
                              : NULL;
    size_t page = 0;
    for (size_t unit = 0; unit < units && w->status == LITRYN_OK; ++unit)
    {
        while (first && page < pages && unit > first[page] + 2)
        {
            ++page;
        }
        if (first && page < pages && unit == first[page] + 2 && native->held_groups[pages + page])
        {
            /* A held group: one piece for its units, their ends as they stand. */
            const size_t group_end = first[page + 1] + 2;
            const size_t from = at(w);
            size_t held = 0;
            for (; unit < group_end && unit < units && w->status == LITRYN_OK; ++unit)
            {
                const litryn_native_html_kept_unit *kept = &native->packet_reuse[unit];
                if (!kept->external || held > SIZE_MAX - kept->length)
                {
                    w->status = LITRYN_ERROR_INVALID_ARGUMENT;
                    break;
                }
                if (kept->absent)
                {
                    absent += native->packet_ends[unit] - i;
                }
                i = native->packet_ends[unit];
                held += kept->length;
                const size_t unit_end = from + held - start;
                if (ends)
                {
                    offsets_push(w, ends, &unit_end, 1);
                }
            }
            if (w->status == LITRYN_OK && held > w->cap - at(w) - w->skipped)
            {
                w->status = LITRYN_ERROR_LIMIT;
            }
            const litryn_section_piece piece = {.at = from,
                                                .length = held,
                                                .unit = pages + page,
                                                .kind = LITRYN_SECTION_GROUP_PIECE};
            if (w->status == LITRYN_OK && held)
            {
                piece_push(w, w->pieces, &piece);
                w->external += held;
            }
            --unit;
            continue;
        }
        const size_t end = native->packet_ends ? native->packet_ends[unit] : length;
        /* A retained unit whose bytes are released (litryn_section_unit_release) has none here:
         * its piece names none until they are made again. */
        const litryn_native_html_kept_unit *kept =
            native->packet_reuse &&
                    (native->packet_reuse[unit].bytes || native->packet_reuse[unit].external)
                ? &native->packet_reuse[unit]
                : NULL;
        const unsigned char *data = kept ? kept->bytes : bytes + i - absent;
        const size_t count = kept ? kept->length : end - i;
        if (kept && kept->absent)
        {
            absent += end - i;
        }
        /* Released bytes stand only as a piece, or where nothing is written. */
        if (!data && count && (!binary || (!w->skip && !(w->pieces && kept->external))))
        {
            w->status = w->status == LITRYN_OK ? LITRYN_ERROR_INVALID_ARGUMENT : w->status;
            break;
        }
        if (!binary)
        {
            base64_feed(&b, data, count);
        }
        else if (kept && w->pieces && kept->external && !w->skip)
        {
            /* An empty unit, a pending page's packet head, is no piece: one would stand where the
             * next unit starts. */
            if (!count)
            {
            }
            else if (count > w->cap - at(w) - w->skipped)
            {
                w->status = LITRYN_ERROR_LIMIT;
            }
            else
            {
                const litryn_section_piece piece = {
                    .at = at(w), .length = count, .unit = unit, .bytes = data, .kind = 2};
                piece_push(w, w->pieces, &piece);
                w->external += count;
            }
        }
        else
        {
            append(w, data, count);
        }
        i = end;
        if (binary && ends && w->status == LITRYN_OK)
        {
            const size_t unit_end = at(w) - start;
            offsets_push(w, ends, &unit_end, 1);
        }
    }
    if (!binary)
    {
        base64_finish(&b);
        raw(w, "\"");
    }
}

static void slice(writer *w, const litryn_evaluated_snapshot *v, litryn_evaluated_bytes b)
{
    hex(w, b.length == 0 ? NULL : v->bytes + b.offset, b.length);
}

static void origin(writer *w, litryn_authored_origin o)
{
    if (o.source_entry != 0)
    {
        /* In an included file (LANGUAGE §7): no range of this document's bytes. */
        raw(w, "[0,0]");
        return;
    }
    raw(w, "[");
    integer(w, (litryn_u64)o.start + (litryn_u64)(o.length ? w->shift : 0));
    raw(w, ",");
    integer(w, (litryn_u64)o.length);
    raw(w, "]");
}

static void rational(writer *w, litryn_quantity_rational r)
{
    raw(w, "[");
    integer(w, r.numerator);
    raw(w, ",");
    integer(w, r.denominator);
    raw(w, r.negative ? ",true]" : ",false]");
}

static void quantity(writer *w, litryn_quantity q)
{
    raw(w, "{\"kind\":");
    number(w, (size_t)q.kind);
    raw(w, ",\"coefficients\":[");
    switch (q.kind)
    {
        case LITRYN_QUANTITY_SCALAR:
            rational(w, q.as.scalar);
            break;
        case LITRYN_QUANTITY_LENGTH:
            rational(w, q.as.length.absolute);
            raw(w, ",");
            rational(w, q.as.length.em);
            break;
        case LITRYN_QUANTITY_RATIO:
            rational(w, q.as.ratio);
            break;
        case LITRYN_QUANTITY_ANGLE:
            rational(w, q.as.angle);
            break;
    }
    raw(w, "]}");
}

static void value(writer *w, const litryn_evaluated_snapshot *v, litryn_command_value q,
                  litryn_evaluated_bytes s)
{
    if (q.type == LITRYN_COMMAND_LIST)
    {
        /* Its items, each a value as a lone input's is written. */
        const litryn_command_bytes list = {.data = s.length ? v->bytes + s.offset : NULL,
                                           .length = s.length};
        raw(w, "{\"list\":[");
        size_t cursor = 0;
        litryn_command_value item;
        for (bool first = true; litryn_command_list_next(list, &cursor, &item); first = false)
        {
            raw(w, first ? "" : ",");
            if (litryn_command_type_bytes(item.type))
            {
                raw(w, "{\"bytes\":");
                hex(w, item.as.string.data, item.as.string.length);
                raw(w, "}");
            }
            else if (item.type == LITRYN_COMMAND_BOOLEAN)
            {
                raw(w, item.as.boolean ? "true" : "false");
            }
            else
            {
                quantity(w, item.as.quantity);
            }
        }
        raw(w, "]}");
    }
    else if ((q.type == LITRYN_COMMAND_COLOR || q.type == LITRYN_COMMAND_PAINT) && !s.length)
    {
        raw(w, "{\"rgb\":");
        number(w, (size_t)q.rgb);
        raw(w, "}");
    }
    else if (litryn_command_type_bytes(q.type))
    {
        raw(w, "{\"bytes\":");
        slice(w, v, s);
        raw(w, "}");
    }
    else if (q.type == LITRYN_COMMAND_BOOLEAN)
    {
        raw(w, q.as.boolean ? "true" : "false");
    }
    else if (q.type == LITRYN_COMMAND_CONTENT)
    {
        raw(w, "{\"ordinal\":");
        number(w, q.as.content.input_ordinal);
        raw(w, ",\"identity\":");
        integer(w, q.as.content.identity);
        raw(w, ",\"version\":");
        integer(w, q.as.content.version);
        raw(w, ",\"handle\":");
        number(w, q.as.content.content.index);
        raw(w, "}");
    }
    else
    {
        quantity(w, q.as.quantity);
    }
}

/* Context i: in a unit from context `unit` on (snapshot 6), a basis in the same unit is written
 * as -(1 + its place in the unit), so the unit's bytes depend on its contexts alone; any other
 * basis, and every basis where `unit` is SIZE_MAX, is its index. */
static litryn_result context_data(writer *w, const litryn_evaluated_snapshot *v, size_t i,
                                  size_t unit)
{
    {
        const litryn_typography_context c = v->contexts[i];
        const litryn_quantity_rational r = c.values->font_size.absolute;
        /* Native inspector metadata admits 0..1e6 pt without applying a CSS
         * font to the outline surface.
         * Exact coefficients remain below.
         * Long double is display-only; no native value is rounded for inspection. */
        const long double pt = 72.0L * (long double)r.numerator / (long double)r.denominator;
        if (r.negative || r.denominator == 0 || c.values->font_size.em.numerator != 0 ||
            pt < 0.0L || pt > 1000000.0L)
        {
            return LITRYN_ERROR_LIMIT;
        }
        raw(w, "{\"family\":");
        hex(w, v->context_text + c.values->font_family.offset, c.values->font_family.length);
        raw(w, ",\"language\":");
        hex(w, v->context_text + c.values->language.offset, c.values->language.length);
        char decimal[48];
        const litryn_u64 scaled = (litryn_u64)(pt * 1000000000.0L + 0.5L);
        (void)snprintf(decimal, sizeof(decimal), "%" PRIu64 ".%09" PRIu64,
                       scaled / UINT64_C(1000000000), scaled % UINT64_C(1000000000));
        raw(w, ",\"pt\":");
        raw(w, decimal);
        raw(w, ",\"exact\":");
        rational(w, r);
        raw(w, ",\"bold\":");
        raw(w, c.values->weight == LITRYN_TYPOGRAPHY_BOLD ? "true" : "false");
        raw(w, ",\"italic\":");
        raw(w, c.values->style == LITRYN_TYPOGRAPHY_ITALIC ? "true" : "false");
        raw(w, ",\"strike\":");
        raw(w, (c.values->decoration & LITRYN_TYPOGRAPHY_STRIKE) != 0 ? "true" : "false");
        raw(w, ",\"suppliers\":[");
        for (size_t j = 0; j < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++j)
        {
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "[");
            number(w, (size_t)c.properties[j].owner.domain);
            raw(w, ",");
            number(w, (size_t)c.properties[j].rank);
            raw(w, ",");
            number(w, (size_t)c.properties[j].contribution);
            raw(w, ",");
            const size_t basis = litryn_typography_basis(v->contexts, v->context_count, i,
                                                         (litryn_typography_property)j);
            if (unit != SIZE_MAX && basis != SIZE_MAX && basis >= unit)
            {
                raw(w, "-");
                number(w, basis - unit + 1);
            }
            else
            {
                index_value(w, basis);
            }
            raw(w, "]");
        }
        raw(w, "]}");
    }
    return w->status;
}

static litryn_result contexts_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->context_count; ++i)
    {
        if (i)
        {
            raw(w, ",");
        }
        const litryn_result r = context_data(w, v, i, SIZE_MAX);
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return w->status;
}

/* Snapshot 6's contexts: units of contexts ending with null, each unit from a cut on, the cuts
 * being the contexts its paragraph units begin with (story_chunks), so a paragraph inserted
 * changes the units of its own contexts and no other. */
static litryn_result contexts_units(writer *w, const litryn_evaluated_snapshot *v,
                                    const size_t *firsts, size_t count,
                                    const litryn_native_html_story *story)
{
    /* Units known for this view: their firsts are these (litryn_snapshot_context_firsts). */
    const bool known = story && story->context_units && story->context_unit_count == count &&
                       (!count || !memcmp(story->context_firsts, firsts, count * sizeof(size_t)));
    for (size_t k = 0; k < count; ++k)
    {
        const size_t first = firsts[k];
        const size_t end = k + 1 < count ? firsts[k + 1] : v->context_count;
        const size_t start = at(w);
        litryn_section_unit *unit = known ? story->context_units[k] : NULL;
        unit_begin(w);
        if (unit)
        {
            /* Written before for contexts that write the same bytes: referred to, unread. */
            if (w->units && w->pieces)
            {
                refer_unit(w, unit, 3);
            }
            else
            {
                append(w, litryn_section_unit_bytes(unit), unit->length);
            }
        }
        else
        {
            raw(w, "[");
            for (size_t i = first; i < end; ++i)
            {
                if (i > first)
                {
                    raw(w, ",");
                }
                const litryn_result r = context_data(w, v, i, first);
                if (r != LITRYN_OK)
                {
                    return r;
                }
            }
            raw(w, "],");
        }
        unit_end(w);
        if (story && story->context_ranges && w->status == LITRYN_OK)
        {
            const size_t range[3] = {first, start, at(w)};
            offsets_push(w, story->context_ranges, range, 3);
        }
    }
    raw(w, "null");
    return w->status;
}

/* Index i of last's contexts or occurrences in now's, when the records [start, was_end) of last
 * became [start, end) of now: the same before them, moved by the difference past them, SIZE_MAX
 * (LITRYN_TYPOGRAPHY_NONE) inside them. */
typedef struct index_window
{
    size_t start, was_end, end;
} index_window;

static size_t window_map(index_window w, size_t i)
{
    return i < w.start ? i : i >= w.was_end && i != SIZE_MAX ? i - w.was_end + w.end : SIZE_MAX;
}

/* Whether context i of x writes what context j of y does: every value contexts_data writes. */
static bool context_values_equal(const litryn_evaluated_snapshot *x, size_t i,
                                 const litryn_evaluated_snapshot *y, size_t j)
{
    const litryn_typography_values *a = x->contexts[i].values;
    const litryn_typography_values *b = y->contexts[j].values;
    const litryn_quantity_rational p = a->font_size.absolute;
    const litryn_quantity_rational q = b->font_size.absolute;
    return p.numerator == q.numerator && p.denominator == q.denominator &&
           p.negative == q.negative && a->font_size.em.numerator == b->font_size.em.numerator &&
           a->font_family.length == b->font_family.length &&
           a->language.length == b->language.length &&
           (a->weight == LITRYN_TYPOGRAPHY_BOLD) == (b->weight == LITRYN_TYPOGRAPHY_BOLD) &&
           (a->style == LITRYN_TYPOGRAPHY_ITALIC) == (b->style == LITRYN_TYPOGRAPHY_ITALIC) &&
           ((a->decoration ^ b->decoration) & LITRYN_TYPOGRAPHY_STRIKE) == 0 &&
           (!a->font_family.length ||
            !memcmp(x->context_text + a->font_family.offset,
                    y->context_text + b->font_family.offset, a->font_family.length)) &&
           (!a->language.length ||
            !memcmp(x->context_text + a->language.offset, y->context_text + b->language.offset,
                    a->language.length));
}

/* Whether the suppliers context i of x and context j of y write are the same, each basis found
 * by walking its ancestors and mapped through w. */
static bool context_suppliers_equal(const litryn_evaluated_snapshot *x, size_t i,
                                    const litryn_evaluated_snapshot *y, size_t j, index_window w)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        const litryn_typography_provenance *s = &x->contexts[i].properties[k];
        const litryn_typography_provenance *t = &y->contexts[j].properties[k];
        const size_t from = litryn_typography_basis(x->contexts, x->context_count, i,
                                                    (litryn_typography_property)k);
        const size_t to = litryn_typography_basis(y->contexts, y->context_count, j,
                                                  (litryn_typography_property)k);
        if (s->owner.domain != t->owner.domain || s->rank != t->rank ||
            s->contribution != t->contribution ||
            (from == LITRYN_TYPOGRAPHY_NONE
                 ? to != from
                 : window_map(w, from) == SIZE_MAX || window_map(w, from) != to))
        {
            return false;
        }
    }
    return true;
}

/* Whether two contexts' properties have the same provenance, field by field: a provenance's
 * padding is never written, so its bytes may differ where every field is equal. */
static bool same_provenance(const litryn_typography_provenance *a,
                            const litryn_typography_provenance *b)
{
    return litryn_flow_owner_same(a->owner, b->owner) && a->property_index == b->property_index &&
           a->route == b->route && a->rank == b->rank && a->contribution == b->contribution &&
           a->parent_basis == b->parent_basis && a->baseline_origin == b->baseline_origin &&
           litryn_authored_handle_equal(a->supplier, b->supplier) &&
           litryn_authored_handle_equal(a->value, b->value) &&
           litryn_authored_handle_equal(a->configuration, b->configuration) &&
           litryn_authored_handle_equal(a->style_binding, b->style_binding) &&
           litryn_authored_handle_equal(a->style_value, b->style_value) &&
           a->has_origin == b->has_origin && litryn_authored_origin_same(a->origin, b->origin);
}

static bool same_properties(const litryn_typography_provenance *a,
                            const litryn_typography_provenance *b)
{
    bool same = true;
    for (size_t k = 0; same && k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        same = same_provenance(&a[k], &b[k]);
    }
    return same;
}

/* Whether contexts_data writes the same bytes for both views: every value it writes compared.
 * A context whose properties record and parent equal the other's, below a prefix of such
 * contexts, writes the same suppliers: its basis walks read only its ancestors, which stand
 * before it (litryn_typography_basis), so its properties are not compared one by one. */
static bool contexts_equal(const litryn_evaluated_snapshot *x, const litryn_evaluated_snapshot *y)
{
    if (x->context_count != y->context_count)
    {
        return false;
    }
    if (x->contexts == y->contexts && x->context_text == y->context_text)
    {
        return true; /* One store's contexts, held by both views. */
    }
    const index_window same = {x->context_count, x->context_count, x->context_count};
    bool same_prefix = true;
    for (size_t i = 0; i < x->context_count; ++i)
    {
        if (!context_values_equal(x, i, y, i))
        {
            return false;
        }
        same_prefix = same_prefix && x->contexts[i].parent == y->contexts[i].parent &&
                      (x->contexts[i].properties == y->contexts[i].properties ||
                       same_properties(x->contexts[i].properties, y->contexts[i].properties));
        if (!same_prefix && !context_suppliers_equal(x, i, y, i, same))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_snapshot_contexts_match(const litryn_evaluated_view *last,
                                             const litryn_evaluated_view *now, bool *equal)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !equal || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *equal = contexts_equal(&x, &y);
    return LITRYN_OK;
}

/* The first context of paragraph i of v, its node's (the parent of its first Text's, a plain
 * paragraph's), or that node's occurrence; the counts past the last. SIZE_MAX when it names no
 * authored node. */
static size_t paragraph_first(const litryn_evaluated_snapshot *v, size_t i, bool occurrence)
{
    if (i == v->paragraph_count)
    {
        return occurrence ? v->occurrence_count : v->context_count;
    }
    const size_t text = v->paragraphs[i].context;
    const size_t node = text < v->context_count ? v->contexts[text].parent : SIZE_MAX;
    if (node >= text || v->contexts[node].identity.domain != LITRYN_FLOW_AUTHORED)
    {
        return SIZE_MAX;
    }
    return occurrence ? v->contexts[node].identity.occurrence : node;
}

/* The contexts or occurrences of paragraphs [p, p + m) of x and [p, p + n) of y, which are the
 * same before them and as many after them. */
static index_window paragraph_window(const litryn_evaluated_snapshot *x,
                                     const litryn_evaluated_snapshot *y, size_t p, size_t m,
                                     size_t n, bool occurrences)
{
    const size_t xc = occurrences ? x->occurrence_count : x->context_count;
    const size_t yc = occurrences ? y->occurrence_count : y->context_count;
    const size_t start = paragraph_first(x, p, occurrences);
    const size_t was_end = paragraph_first(x, p + m, occurrences);
    const size_t end = paragraph_first(y, p + n, occurrences);
    if (start != paragraph_first(y, p, occurrences) || start == SIZE_MAX || was_end == SIZE_MAX ||
        end == SIZE_MAX || was_end < start || end < start || was_end > xc || end > yc ||
        xc - was_end != yc - end)
    {
        return (index_window){SIZE_MAX, SIZE_MAX, SIZE_MAX};
    }
    return (index_window){start, was_end, end};
}

/* Whether occurrence i of x stands where occurrence j of y does: the same owner kind, call and
 * placement, its parent and context mapped. A body item's edge moves with the items before it,
 * and a node lowered again has a new handle: neither is compared (a stage taking a Text's records
 * compares its handle itself). */
static bool occurrence_equal(const litryn_evaluated_snapshot *x, size_t i,
                             const litryn_evaluated_snapshot *y, size_t j, index_window o,
                             index_window c)
{
    const litryn_evaluated_occurrence *a = &x->occurrences[i];
    const litryn_evaluated_occurrence *b = &y->occurrences[j];
    return a->source.owner.domain == b->source.owner.domain &&
           window_map(o, a->source.owner.occurrence) == b->source.owner.occurrence &&
           a->source.owner.construction == b->source.owner.construction &&
           window_map(o, a->source.parent) == b->source.parent &&
           a->source.invocation == b->source.invocation && a->source.forward == b->source.forward &&
           a->source.call == b->source.call && a->source.has_reference == b->source.has_reference &&
           !a->source.has_reference && !a->source.note_mark && !b->source.note_mark &&
           window_map(c, a->source.context) == b->source.context && a->component == b->component &&
           a->depth == b->depth && a->forward == b->forward;
}

litryn_result litryn_snapshot_range_match(const litryn_evaluated_view *last,
                                          const litryn_evaluated_view *now, size_t p, size_t m,
                                          size_t n, bool *equal)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !equal || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK || p > x.paragraph_count ||
        m > x.paragraph_count - p || p > y.paragraph_count || n > y.paragraph_count - p)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *equal = false;
    if (p == x.paragraph_count || p == y.paragraph_count)
    {
        return LITRYN_OK;
    }
    const index_window c = paragraph_window(&x, &y, p, m, n, false);
    const index_window o = paragraph_window(&x, &y, p, m, n, true);
    if (c.start == SIZE_MAX || o.start == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    /* Contexts: as contexts_equal compares them, each one past the window with its mapped
     * counterpart; one whose parent, mapped, and properties record are the other's, below such
     * contexts only, has the same suppliers. */
    bool same_prefix = true;
    for (size_t i = 0; i < x.context_count; ++i)
    {
        const size_t j = window_map(c, i);
        if (j == SIZE_MAX)
        {
            continue;
        }
        const size_t parent = window_map(c, x.contexts[i].parent);
        if (!context_values_equal(&x, i, &y, j) ||
            (x.contexts[i].parent != SIZE_MAX && parent == SIZE_MAX) ||
            window_map(o, x.contexts[i].identity.occurrence) != y.contexts[j].identity.occurrence ||
            x.contexts[i].identity.domain != y.contexts[j].identity.domain)
        {
            return LITRYN_OK;
        }
        same_prefix = same_prefix && parent == y.contexts[j].parent &&
                      (x.contexts[i].properties == y.contexts[j].properties ||
                       same_properties(x.contexts[i].properties, y.contexts[j].properties));
        if (parent != y.contexts[j].parent ||
            (!same_prefix && !context_suppliers_equal(&x, i, &y, j, c)))
        {
            return LITRYN_OK;
        }
    }
    for (size_t i = 0; i < x.occurrence_count; ++i)
    {
        const size_t j = window_map(o, i);
        if (j != SIZE_MAX && !occurrence_equal(&x, i, &y, j, o, c))
        {
            return LITRYN_OK;
        }
    }
    *equal = true;
    return LITRYN_OK;
}

/* Each component's call and occurrence: its place in the tree (parent, preorder end) is the
 * publication packet's alone (OUTPUT "Publication packet (version 19)"), which the browser reads it
 * from. */
static void components_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->component_count; ++i)
    {
        const litryn_evaluated_component c = v->components[i];
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, c.call);
        raw(w, ",");
        number(w, c.occurrence);
        raw(w, "]");
    }
}

static void calls_data(writer *w, const litryn_evaluated_snapshot *v)
{
    for (size_t i = 0; i < v->call_count; ++i)
    {
        const litryn_evaluated_call c = v->calls[i];
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"identity\":");
        integer(w, c.identity);
        raw(w, ",\"appearances\":");
        number(w, c.occurrence_count);
        raw(w, ",\"invocation\":");
        origin(w, c.whole);
        raw(w, ",\"name\":");
        origin(w, c.name);
        raw(w, ",\"header\":");
        origin(w, c.header);
        /* A problem's stand-in, which the editor marks on the page; absent on every other call. */
        if (c.problem)
        {
            raw(w, ",\"problem\":true");
        }
        /* A library's setup has offsets in that library's bytes, not this document's. */
        raw(w, ",\"setup\":");
        if (c.setup.library_call)
        {
            raw(w, "null,\"payload\":null");
        }
        else
        {
            origin(w, c.setup.whole);
            raw(w, ",\"payload\":");
            origin(w, c.setup.payload);
        }
        raw(w, ",\"route\":[");
        for (size_t j = 0; j < c.definition_count; ++j)
        {
            const litryn_evaluated_definition d = v->definitions[c.first_definition + j];
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "{\"name\":");
            slice(w, v, d.name);
            raw(w, ",\"ordinal\":");
            number(w, d.ordinal);
            raw(w, "}");
        }
        raw(w, "],\"fields\":[");
        for (size_t j = 0; j < c.field_count; ++j)
        {
            const litryn_evaluated_field f = v->fields[c.first_field + j];
            if (j)
            {
                raw(w, ",");
            }
            raw(w, "{\"name\":");
            slice(w, v, f.name);
            raw(w, ",\"type\":");
            number(w, (size_t)f.type);
            raw(w, ",\"presence\":");
            number(w, (size_t)f.input.presence);
            raw(w, ",\"ordered\":");
            raw(w, f.ordered ? "true" : "false");
            raw(w, ",\"default\":");
            if (f.has_default)
            {
                value(w, v, f.default_value, f.default_string);
            }
            else
            {
                raw(w, "null");
            }
            raw(w, ",\"value\":");
            if (f.input.presence == LITRYN_COMMAND_ABSENT)
            {
                raw(w, "null");
            }
            else
            {
                value(w, v, f.input.value, f.string);
            }
            raw(w, ",\"origin\":");
            if (f.input.has_supplier)
            {
                origin(w, f.input.value_origin);
            }
            else
            {
                raw(w, "null");
            }
            raw(w, "}");
        }
        raw(w, "]}");
    }
}

static litryn_result semantic_data(writer *w, const litryn_evaluated_snapshot *v)
{
    raw(w, "\"text\":");
    hex(w, v->text, v->text_length);
    raw(w, ",\"paragraphs\":[");
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_text_paragraph p = v->paragraphs[i];
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, p.logical_start);
        raw(w, ",");
        number(w, p.logical_length);
        raw(w, ",");
        number(w, p.first_item);
        raw(w, ",");
        number(w, p.item_count);
        raw(w, ",");
        number(w, p.first_mapping);
        raw(w, ",");
        number(w, p.mapping_count);
        raw(w, "]");
    }
    raw(w, "],\"items\":[");
    size_t item_at = 0;
    for (size_t i = 0; i < v->item_count; ++i)
    {
        const litryn_text_item t = litryn_evaluated_item_at(v, &item_at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "[");
        number(w, t.logical_start);
        raw(w, ",");
        number(w, t.logical_length);
        raw(w, ",");
        number(w, t.context);
        raw(w, ",");
        number(w, (size_t)t.kind);
        raw(w, "]");
    }
    raw(w, "],\"contexts\":[");
    const litryn_result contexts = contexts_data(w, v);
    if (contexts != LITRYN_OK)
    {
        return contexts;
    }
    raw(w, "],\"components\":[");
    components_data(w, v);
    raw(w, "],\"mappings\":[");
    size_t mapping_at = 0;
    for (size_t i = 0; i < v->mapping_count; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(v, &mapping_at, i);
        if (i)
        {
            raw(w, ",");
        }
        raw(w, "{\"start\":");
        number(w, m.source.logical_start);
        raw(w, ",\"length\":");
        number(w, m.source.logical_length);
        raw(w, ",\"component\":");
        index_value(w, m.component);
        raw(w, ",\"domain\":");
        number(w, (size_t)m.source.owner.domain);
        raw(w, ",\"occurrence\":");
        number(w, m.source.owner.occurrence);
        raw(w, ",\"referenceCall\":");
        index_value(w, v->occurrences[m.source.owner.occurrence].source.reference_call);
        raw(w, ",\"construction\":");
        number(w, m.source.owner.construction);
        raw(w, ",\"context\":");
        number(w, m.source.context);
        raw(w, ",\"source\":");
        origin(w, m.source.origin);
        raw(w, ",\"generated\":[");
        integer(w, (litryn_u64)m.source.generated_start);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_length);
        raw(w, "]}");
    }
    raw(w, "],\"calls\":[");
    calls_data(w, v);
    raw(w, "]}");
    return w->status;
}

/* Snapshot 5: one story's semantic data as units whose bytes do not depend on where the
 * story's text sits. A unit holds a paragraph with the text, items and mappings since
 * the previous one, relative to its own start; `bindings` carries its source, occurrence,
 * construction and context bases, each less the previous chunk's, in units of paragraphs as
 * the edit targets are. Cumulative positions follow from the unit order. */
static void unit_begin(writer *w)
{
    if (w->units && w->status == LITRYN_OK)
    {
        const size_t here = at(w);
        offsets_push(w, w->units, &here, 1);
    }
}

static void unit_end(writer *w)
{
    unit_begin(w);
}

/* A story's snapshot write: what its last write left, and what this one leaves (NULL: nothing),
 * the units it makes listed in made. */
typedef struct story_write
{
    const litryn_snapshot_written *last;
    litryn_snapshot_written *next;
    litryn_vector *made;
    litryn_vector values; /* Scratch: a targets unit's values. */
} story_write;

/* Keeps the unit at [start, at(w)) in next's `units`, with its count values: `same` (last's unit
 * it referred to) held, else a unit made of the bytes written there, or none when `keepable` is
 * false. Any failure keeps nothing of the write, never failing it. */
static void unit_keep(writer *w, story_write *s, litryn_vector *units, litryn_vector *values,
                      litryn_section_unit *same, bool keepable, size_t start, const void *now,
                      size_t count)
{
    litryn_snapshot_written *next = s->next;
    if (!next || next->failed || w->status != LITRYN_OK)
    {
        return;
    }
    written_unit kept = {NULL, values->length, count};
    bool failed = litryn_vector_append(values, now, count) != LITRYN_OK;
    if (!failed && same)
    {
        litryn_section_unit_hold(same);
        kept.unit = same;
    }
    else if (!failed && keepable)
    {
        /* Written whole into the buffer since start: nothing it refers to stands inside. */
        const size_t from = start - w->external;
        failed =
            start < w->external || from > w->bytes.length ||
            litryn_section_unit_create(next->allocator, (const unsigned char *)w->bytes.data + from,
                                       w->bytes.length - from, &kept.unit) != LITRYN_OK;
        const litryn_snapshot_made made = {start, kept.unit};
        failed = failed || litryn_vector_append(s->made, &made, 1) != LITRYN_OK;
    }
    failed = failed || litryn_vector_append(units, &kept, 1) != LITRYN_OK;
    if (failed)
    {
        litryn_section_unit_drop(kept.unit);
        next->failed = true;
    }
}

/* Whether an owner's origins are source positions: authored text's and source trivia's. A
 * generated origin is none (semantic_flow.h): a unit writes it as it is, never relative to its
 * chunk's source base, which it takes no part in. */
static bool positioned(litryn_flow_domain domain)
{
    return domain == LITRYN_FLOW_AUTHORED || domain == LITRYN_FLOW_SOURCE_TRIVIA;
}

typedef struct chunk_bases
{
    litryn_u64 source;
    size_t occurrence, construction, context;
} chunk_bases;

/* The bases of the records [first_item, item_end) and [first_mapping, mapping_end): chunk c's,
 * found when the view built it, when they are exactly its records (a story's origins all lie in
 * its source once shifted, so the least shifted is the least shifted by as much). */
static chunk_bases chunk_bases_of(const litryn_evaluated_snapshot *v, size_t c, size_t first_item,
                                  size_t item_end, size_t first_mapping, size_t mapping_end,
                                  litryn_i64 shift)
{
    chunk_bases b = {UINT64_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const litryn_text_chunk_place *places = v->records.chunks;
    const size_t n = v->records.chunk_count;
    /* A view's places partition its records in order (evaluated_view checks it), so a chunk's
     * records end where the next one's begin, or with the view's: its chunk is not read. */
    if (c < n && places[c].item == first_item && places[c].mapping == first_mapping &&
        (c + 1 < n ? places[c + 1].item : v->item_count) == item_end &&
        (c + 1 < n ? places[c + 1].mapping : v->mapping_count) == mapping_end)
    {
        const litryn_evaluated_chunk_bases *k = &v->bases[c];
        const litryn_u64 moved =
            k->source == UINT64_MAX ? UINT64_MAX : k->source + (litryn_u64)shift;
        b = (chunk_bases){moved < k->empty_source ? moved : k->empty_source, k->occurrence,
                          k->construction, k->context};
    }
    else
    {
        size_t at = 0;
        for (size_t i = first_item; i < item_end; ++i)
        {
            const size_t context = litryn_evaluated_item_at(v, &at, i).context;
            b.context = context < b.context ? context : b.context;
        }
        at = 0;
        for (size_t i = first_mapping; i < mapping_end; ++i)
        {
            const litryn_text_mapping m = litryn_text_mapping_at(&v->records, &at, i);
            const litryn_u64 start =
                (litryn_u64)m.origin.start + (litryn_u64)(m.origin.length ? shift : 0);
            b.source = start < b.source && !m.origin.source_entry && positioned(m.owner.domain)
                           ? start
                           : b.source;
            b.occurrence = m.owner.occurrence < b.occurrence ? m.owner.occurrence : b.occurrence;
            b.construction =
                m.owner.construction < b.construction ? m.owner.construction : b.construction;
            b.context = m.context < b.context ? m.context : b.context;
        }
    }
    return (chunk_bases){
        b.source == UINT64_MAX ? 0 : b.source, b.occurrence == SIZE_MAX ? 0 : b.occurrence,
        b.construction == SIZE_MAX ? 0 : b.construction, b.context == SIZE_MAX ? 0 : b.context};
}

/* Signed where a value may precede its unit: nothing here assumes source order. */
static void relative(writer *w, size_t value, size_t base)
{
    if (value >= base)
    {
        number(w, value - base);
    }
    else
    {
        raw(w, "-");
        number(w, base - value);
    }
}

static void chunk_data(writer *w, const litryn_evaluated_snapshot *v,
                       const litryn_text_paragraph *p, size_t text_start, size_t text_end,
                       size_t first_item, size_t item_end, size_t first_mapping, size_t mapping_end,
                       const chunk_bases *b)
{
    unit_begin(w);
    raw(w, "{\"t\":");
    hex(w, v->text + text_start, text_end - text_start);
    raw(w, ",\"p\":");
    if (p)
    {
        raw(w, "[");
        relative(w, p->logical_start, text_start);
        raw(w, ",");
        number(w, p->logical_length);
        raw(w, ",");
        relative(w, p->first_item, first_item);
        raw(w, ",");
        number(w, p->item_count);
        raw(w, ",");
        relative(w, p->first_mapping, first_mapping);
        raw(w, ",");
        number(w, p->mapping_count);
        raw(w, "]");
    }
    else
    {
        raw(w, "null");
    }
    raw(w, ",\"i\":[");
    size_t at = 0;
    for (size_t i = first_item; i < item_end; ++i)
    {
        const litryn_text_item t = litryn_evaluated_item_at(v, &at, i);
        raw(w, i == first_item ? "[" : ",[");
        relative(w, t.logical_start, text_start);
        raw(w, ",");
        number(w, t.logical_length);
        raw(w, ",");
        relative(w, t.context, b->context);
        raw(w, ",");
        number(w, (size_t)t.kind);
        raw(w, "]");
    }
    raw(w, "],\"m\":[");
    for (size_t i = first_mapping; i < mapping_end; ++i)
    {
        const litryn_evaluated_mapping m = litryn_evaluated_mapping_at(v, &at, i);
        raw(w, i == first_mapping ? "[" : ",[");
        relative(w, m.source.logical_start, text_start);
        raw(w, ",");
        number(w, m.source.logical_length);
        raw(w, ",");
        index_value(w, m.component);
        raw(w, ",");
        number(w, (size_t)m.source.owner.domain);
        raw(w, ",");
        relative(w, m.source.owner.occurrence, b->occurrence);
        raw(w, ",");
        index_value(w, v->occurrences[m.source.owner.occurrence].source.reference_call);
        raw(w, ",");
        relative(w, m.source.owner.construction, b->construction);
        raw(w, ",");
        relative(w, m.source.context, b->context);
        raw(w, ",");
        /* An included file's text has no range of this document's bytes (LANGUAGE §7). */
        const bool foreign = m.source.origin.source_entry != 0;
        const litryn_u64 start =
            (litryn_u64)m.source.origin.start + (litryn_u64)(m.source.origin.length ? w->shift : 0);
        integer(w, foreign ? 0 : positioned(m.source.owner.domain) ? start - b->source : start);
        raw(w, ",");
        integer(w, foreign ? 0 : (litryn_u64)m.source.origin.length);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_start);
        raw(w, ",");
        integer(w, (litryn_u64)m.source.generated_length);
        raw(w, "]");
    }
    raw(w, "]},");
    unit_end(w);
}

/* Bases and contents visit the same ranges in the same order, once each. */
typedef struct chunk_range
{
    size_t text, item, mapping;
} chunk_range;

static chunk_range chunk_end(const litryn_evaluated_snapshot *v, const litryn_text_paragraph *p,
                             chunk_range at)
{
    chunk_range end = at;
    if (p)
    {
        end.text = p->logical_start + p->logical_length;
        end.item = p->first_item + p->item_count;
        end.mapping = p->first_mapping + p->mapping_count;
    }
    else
    {
        end = (chunk_range){v->text_length, v->item_count, v->mapping_count};
    }
    end.text = end.text < at.text ? at.text : end.text;
    end.item = end.item < at.item ? at.item : end.item;
    end.mapping = end.mapping < at.mapping ? at.mapping : end.mapping;
    return end;
}

/* A retained story moved as a whole in the source. Its bindings carry the new
 * bases. A mapping's source position is relative to that base, except that an
 * empty origin stays put and a generated origin is written absolutely. Keep
 * the unit only when each position moves with the base and no absolute origin
 * moves. The supplier reaches prove this without reading the mappings. */
static bool chunk_translates(const litryn_evaluated_snapshot *v, size_t i, chunk_range at,
                             chunk_range end)
{
    if (i >= v->records.chunk_count)
    {
        return false;
    }
    const litryn_text_chunk_place *place = &v->records.chunks[i];
    const litryn_text_chunk *chunk = place->chunk;
    if (!chunk->reaches || place->mapping != at.mapping ||
        chunk->mapping_count != end.mapping - at.mapping || place->item != at.item ||
        chunk->item_count != end.item - at.item)
    {
        return false;
    }
    const litryn_evaluated_chunk_bases *bases = &v->bases[i];
    if (bases->source != UINT64_MAX && bases->empty_source != UINT64_MAX)
    {
        return false;
    }
    for (size_t j = 0; j < chunk->supplier_count; ++j)
    {
        if (chunk->reaches[j].start != INT64_MAX &&
            !positioned(v->records.suppliers[place->supplier + j].owner.domain))
        {
            return false;
        }
    }
    return true;
}

/* Chunk i's ranges, as story_chunks visits them. */
static void chunk_ranges_of(const litryn_evaluated_snapshot *v, chunk_range *starts, size_t count)
{
    chunk_range from = {0};
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        starts[i] = from;
        from = chunk_end(v, p, from);
    }
    starts[count] = from;
}

/* Whether chunk_data writes the same bytes for chunk i of x and chunk j of y: its values compared,
 * not written. Fresh views only (no shift). */
static bool chunk_equal(const litryn_evaluated_snapshot *x, const chunk_range *xs, size_t i,
                        const litryn_evaluated_snapshot *y, const chunk_range *ys, size_t j,
                        bool held)
{
    const chunk_range xa = xs[i];
    const chunk_range xe = xs[i + 1];
    const chunk_range ya = ys[j];
    const chunk_range ye = ys[j + 1];
    const litryn_text_paragraph *xp = i < x->paragraph_count ? &x->paragraphs[i] : NULL;
    const litryn_text_paragraph *yp = j < y->paragraph_count ? &y->paragraphs[j] : NULL;
    /* Both views hold the same chunk as these records: the text is its own, the same bytes. */
    const bool both = held && i < x->records.chunk_count && j < y->records.chunk_count &&
                      x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
                      x->records.chunks[i].logical == xa.text &&
                      y->records.chunks[j].logical == ya.text;
    if (!xp != !yp || xe.text - xa.text != ye.text - ya.text ||
        xe.item - xa.item != ye.item - ya.item ||
        xe.mapping - xa.mapping != ye.mapping - ya.mapping ||
        /* An empty story's text has no storage, which memcmp may not be given. */
        (!both && xe.text > xa.text &&
         memcmp(x->text + xa.text, y->text + ya.text, xe.text - xa.text)))
    {
        return false;
    }
    if (xp &&
        (xp->logical_start - xa.text != yp->logical_start - ya.text ||
         xp->logical_length != yp->logical_length ||
         xp->first_item - xa.item != yp->first_item - ya.item || xp->item_count != yp->item_count ||
         xp->first_mapping - xa.mapping != yp->first_mapping - ya.mapping ||
         xp->mapping_count != yp->mapping_count))
    {
        return false;
    }
    const chunk_bases xb = chunk_bases_of(x, i, xa.item, xe.item, xa.mapping, xe.mapping, 0);
    const chunk_bases yb = chunk_bases_of(y, j, ya.item, ye.item, ya.mapping, ye.mapping, 0);
    if (held && i < x->records.chunk_count && j < y->records.chunk_count &&
        x->records.chunks[i].chunk == y->records.chunks[j].chunk &&
        x->records.chunks[i].item == xa.item && y->records.chunks[j].item == ya.item &&
        x->records.chunks[i].mapping == xa.mapping && y->records.chunks[j].mapping == ya.mapping &&
        x->records.chunks[i].chunk->item_count == xe.item - xa.item &&
        x->records.chunks[i].chunk->mapping_count == xe.mapping - xa.mapping)
    {
        /* The same chunk, held by both views: the same records. What a mapping writes beyond its
         * record is its supplier's, relative to the bases; an item's context is its first
         * mapping's supplier's. */
        const litryn_text_chunk *c = x->records.chunks[i].chunk;
        const litryn_text_supplier *ss = x->records.suppliers + x->records.chunks[i].supplier;
        const litryn_text_supplier *ts = y->records.suppliers + y->records.chunks[j].supplier;
        for (size_t k = 0; k < c->supplier_count; ++k)
        {
            const litryn_text_supplier *s = &ss[k];
            const litryn_text_supplier *t = &ts[k];
            const litryn_evaluated_occurrence *so = &x->occurrences[s->owner.occurrence];
            const litryn_evaluated_occurrence *to = &y->occurrences[t->owner.occurrence];
            if (s->owner.domain != t->owner.domain ||
                s->owner.occurrence - xb.occurrence != t->owner.occurrence - yb.occurrence ||
                so->component != to->component ||
                so->source.reference_call != to->source.reference_call ||
                s->owner.construction - xb.construction !=
                    t->owner.construction - yb.construction ||
                s->context - xb.context != t->context - yb.context ||
                (positioned(s->owner.domain) ? (litryn_u64)s->origin_base - xb.source !=
                                                   (litryn_u64)t->origin_base - yb.source
                                             : s->origin_base != t->origin_base))
            {
                return false;
            }
        }
        return true;
    }
    size_t xi = 0;
    size_t yi = 0;
    for (size_t k = 0; k < xe.item - xa.item; ++k)
    {
        const litryn_text_item s = litryn_evaluated_item_at(x, &xi, xa.item + k);
        const litryn_text_item t = litryn_evaluated_item_at(y, &yi, ya.item + k);
        if (s.logical_start - xa.text != t.logical_start - ya.text ||
            s.logical_length != t.logical_length ||
            s.context - xb.context != t.context - yb.context || s.kind != t.kind)
        {
            return false;
        }
    }
    for (size_t k = 0; k < xe.mapping - xa.mapping; ++k)
    {
        const litryn_evaluated_mapping mx = litryn_evaluated_mapping_at(x, &xi, xa.mapping + k);
        const litryn_evaluated_mapping my = litryn_evaluated_mapping_at(y, &yi, ya.mapping + k);
        const litryn_evaluated_mapping *m = &mx;
        const litryn_evaluated_mapping *n = &my;
        if (m->source.logical_start - xa.text != n->source.logical_start - ya.text ||
            m->source.logical_length != n->source.logical_length || m->component != n->component ||
            m->source.owner.domain != n->source.owner.domain ||
            m->source.owner.occurrence - xb.occurrence !=
                n->source.owner.occurrence - yb.occurrence ||
            x->occurrences[m->source.owner.occurrence].source.reference_call !=
                y->occurrences[n->source.owner.occurrence].source.reference_call ||
            m->source.owner.construction - xb.construction !=
                n->source.owner.construction - yb.construction ||
            m->source.context - xb.context != n->source.context - yb.context ||
            (positioned(m->source.owner.domain)
                 ? (litryn_u64)m->source.origin.start - xb.source !=
                       (litryn_u64)n->source.origin.start - yb.source
                 : m->source.origin.start != n->source.origin.start) ||
            m->source.origin.length != n->source.origin.length ||
            m->source.generated_start != n->source.generated_start ||
            m->source.generated_length != n->source.generated_length)
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_snapshot_chunks_match(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !match || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK || count != y.paragraph_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t old_count = x.paragraph_count + 1;
    if (old_count > SIZE_MAX / sizeof(chunk_range) - 1 ||
        count > SIZE_MAX / sizeof(chunk_range) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_allocator a = litryn_allocator_system();
    chunk_range *xs = NULL;
    chunk_range *ys = NULL;
    litryn_result s = litryn_allocate(a, (old_count + 1) * sizeof(chunk_range),
                                      _Alignof(chunk_range), (void **)&xs);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range),
                            (void **)&ys);
    }
    if (s == LITRYN_OK)
    {
        chunk_ranges_of(&x, xs, old_count);
        chunk_ranges_of(&y, ys, count);
        for (size_t i = 0; i < count && s == LITRYN_OK; ++i)
        {
            match[i] = SIZE_MAX;
            const size_t from_end = count - i;
            const size_t candidates[2] = {i,
                                          from_end <= old_count ? old_count - from_end : SIZE_MAX};
            for (size_t c = 0; c < 2; ++c)
            {
                const size_t j = candidates[c];
                if (j >= old_count)
                {
                    continue;
                }
                const bool equal = chunk_equal(&y, ys, i, &x, xs, j, true);
                if (verify && equal != chunk_equal(&y, ys, i, &x, xs, j, false))
                {
                    s = LITRYN_ERROR_INVALID_ARGUMENT; /* A held chunk's shortcut disagrees. */
                    break;
                }
                if (equal)
                {
                    match[i] = j;
                    break;
                }
            }
        }
    }
    litryn_deallocate(a, ys, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    litryn_deallocate(a, xs, (old_count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    return s;
}

litryn_result litryn_snapshot_chunks_in_place(const litryn_evaluated_view *last,
                                              const litryn_evaluated_view *now, size_t *match,
                                              size_t count, bool verify, size_t *changed)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !match || !changed || litryn_evaluated_get(last, &x) != LITRYN_OK ||
        litryn_evaluated_get(now, &y) != LITRYN_OK || count != y.paragraph_count + 1 ||
        x.paragraph_count != y.paragraph_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(chunk_range) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_allocator a = litryn_allocator_system();
    chunk_range *xs = NULL;
    chunk_range *ys = NULL;
    litryn_result s =
        litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range), (void **)&xs);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range),
                            (void **)&ys);
    }
    *changed = 0;
    if (s == LITRYN_OK)
    {
        chunk_ranges_of(&x, xs, count);
        chunk_ranges_of(&y, ys, count);
        /* A view that took the last one's records but for the chunks its realization made again
         * states every other chunk the last one's at its bases: each writes as it did, relative
         * to them. */
        litryn_evaluated_taken t = {0};
        const bool taken = litryn_evaluated_taken_from(now, last, &t) && !t.moved;
        for (size_t i = 0, j = 0; i < count && s == LITRYN_OK; ++i)
        {
            const bool again = j < t.made_count && t.made[j] == i;
            j += again;
            const bool stated = taken && !again;
            const bool equal = stated || chunk_equal(&y, ys, i, &x, xs, i, true);
            if (verify && equal != chunk_equal(&y, ys, i, &x, xs, i, false))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* A held chunk's shortcut disagrees. */
            }
            match[i] = equal ? i : SIZE_MAX;
            *changed += !equal;
        }
    }
    litryn_deallocate(a, ys, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    litryn_deallocate(a, xs, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    return s;
}

litryn_result litryn_snapshot_chunks_range(const litryn_evaluated_view *last,
                                           const litryn_evaluated_view *now, size_t *match,
                                           size_t count, bool verify, size_t *first,
                                           size_t *was_count, size_t *now_count)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || !match || !first || !was_count || !now_count ||
        litryn_evaluated_get(last, &x) != LITRYN_OK || litryn_evaluated_get(now, &y) != LITRYN_OK ||
        count != y.paragraph_count + 1)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t old_count = x.paragraph_count + 1;
    if (old_count > SIZE_MAX / sizeof(chunk_range) - 1 ||
        count > SIZE_MAX / sizeof(chunk_range) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_allocator a = litryn_allocator_system();
    chunk_range *xs = NULL;
    chunk_range *ys = NULL;
    litryn_result s = litryn_allocate(a, (old_count + 1) * sizeof(chunk_range),
                                      _Alignof(chunk_range), (void **)&xs);
    if (s == LITRYN_OK)
    {
        s = litryn_allocate(a, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range),
                            (void **)&ys);
    }
    size_t front = 0;
    size_t back = 0;
    const size_t least = count < old_count ? count : old_count;
    if (s == LITRYN_OK)
    {
        chunk_ranges_of(&x, xs, old_count);
        chunk_ranges_of(&y, ys, count);
        /* The chunks writing as they did at their own index, then those at theirs from the end,
         * never the same chunk twice. */
        for (bool equal = true; s == LITRYN_OK && equal && front < least;)
        {
            equal = chunk_equal(&y, ys, front, &x, xs, front, true);
            if (verify && equal != chunk_equal(&y, ys, front, &x, xs, front, false))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT; /* A held chunk's shortcut disagrees. */
            }
            front += equal;
        }
        for (bool equal = true; s == LITRYN_OK && equal && front + back < least;)
        {
            const size_t i = count - 1 - back;
            const size_t j = old_count - 1 - back;
            equal = chunk_equal(&y, ys, i, &x, xs, j, true);
            if (verify && equal != chunk_equal(&y, ys, i, &x, xs, j, false))
            {
                s = LITRYN_ERROR_INVALID_ARGUMENT;
            }
            back += equal;
        }
    }
    litryn_deallocate(a, ys, (count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    litryn_deallocate(a, xs, (old_count + 1) * sizeof(chunk_range), _Alignof(chunk_range));
    if (s != LITRYN_OK)
    {
        return s;
    }
    for (size_t i = 0; i < count; ++i)
    {
        match[i] = i < front ? i : i >= count - back ? i - count + old_count : SIZE_MAX;
    }
    *first = front;
    *was_count = old_count - back - front;
    *now_count = count - back - front;
    return LITRYN_OK;
}

/* Snapshot 5 cuts a story's bindings and edit targets into units at paragraph boundaries chosen
 * by the paragraph's own text: after paragraph i when its first 16 text bytes hash to 31 of 32,
 * or when the unit holds UNIT_PARAGRAPHS paragraphs. A cut depends on its paragraph alone, so an
 * edit changes the units holding it and the next one, and a paragraph inserted moves no cut. */
#define UNIT_PARAGRAPHS 128u

static bool unit_cut(const litryn_evaluated_snapshot *v, size_t text_start, size_t text_end,
                     size_t held)
{
    if (held >= UNIT_PARAGRAPHS)
    {
        return true;
    }
    litryn_u64 h = 0xcbf29ce484222325u;
    const size_t end = text_end - text_start > 16 ? text_start + 16 : text_end;
    for (size_t i = text_start; i < end; ++i)
    {
        h = (h ^ v->text[i]) * 0x100000001b3u;
    }
    return (h >> 59 & 31) == 31;
}

/* value - base, signed: a decimal string, so the reader adds it exactly to a u64 base. */
static void difference(writer *w, litryn_u64 value, litryn_u64 base)
{
    char s[22];
    const char *p = digits(s, value >= base ? value - base : base - value);
    raw(w, value >= base ? "\"" : "\"-");
    append(w, p, (size_t)(s + 22 - p));
    raw(w, "\"");
}

/* A story's chunks as its snapshot writes them (each paragraph, then the remainder): where each
 * one's records start, its bases, and whether a bindings and targets unit ends with it (unit_cut).
 * One walk serves the bindings, the edit targets and the context units. */
typedef struct outline_chunk
{
    chunk_range at;
    chunk_bases bases;
    bool cut;
} outline_chunk;

/* v's chunks, paragraph_count + 1 of them, then their end (*out, paragraph_count + 2 entries, the
 * caller's to free with outline_free). Bases are shifted by shift (a retained story's). */
static litryn_result outline_make(litryn_allocator a, const litryn_evaluated_snapshot *v,
                                  litryn_i64 shift, outline_chunk **out)
{
    const size_t count = v->paragraph_count + 1;
    if (count > SIZE_MAX / sizeof(outline_chunk) - 1)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    outline_chunk *o = NULL;
    const litryn_result r =
        litryn_allocate(a, (count + 1) * sizeof(*o), _Alignof(outline_chunk), (void **)&o);
    if (r != LITRYN_OK)
    {
        return r;
    }
    chunk_range at = {0};
    size_t held = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        const chunk_range end = chunk_end(v, p, at);
        ++held;
        const bool cut = !p || unit_cut(v, at.text, end.text, held);
        o[i] = (outline_chunk){
            at, chunk_bases_of(v, i, at.item, end.item, at.mapping, end.mapping, shift), cut};
        held = cut ? 0 : held;
        at = end;
    }
    o[count] = (outline_chunk){.at = at, .cut = true};
    *out = o;
    return LITRYN_OK;
}

static void outline_free(litryn_allocator a, const litryn_evaluated_snapshot *v, outline_chunk *o)
{
    if (o)
    {
        litryn_deallocate(a, o, (v->paragraph_count + 2) * sizeof(*o), _Alignof(outline_chunk));
    }
}

/* The first context of each of v's context units: the first context, then each one a bindings
 * unit's first chunk is based on past the one before (story_chunks' units), so a paragraph
 * inserted changes the units of its own contexts and no other. */
static litryn_result context_firsts(const litryn_evaluated_snapshot *v, const outline_chunk *o,
                                    litryn_vector *firsts)
{
    firsts->length = 0;
    if (!v->context_count)
    {
        return LITRYN_OK;
    }
    const size_t zero = 0;
    litryn_result r = litryn_vector_append(firsts, &zero, 1);
    size_t cut = 0; /* The last base taken; zero none. */
    for (size_t i = 0; r == LITRYN_OK && i <= v->paragraph_count; ++i)
    {
        const size_t context = o[i].bases.context;
        if ((!i || o[i - 1].cut) && context && cut < context)
        {
            cut = context;
            r = context < v->context_count ? litryn_vector_append(firsts, &context, 1) : r;
        }
    }
    return r;
}

/* Whether context i of x and context j of y write the same suppliers in units from x_first and
 * y_first: each basis inside its unit at the same place there, any other the same index. */
static bool context_suppliers_written_equal(const litryn_evaluated_snapshot *x, size_t i,
                                            size_t x_first, const litryn_evaluated_snapshot *y,
                                            size_t j, size_t y_first)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        const litryn_typography_provenance *s = &x->contexts[i].properties[k];
        const litryn_typography_provenance *u = &y->contexts[j].properties[k];
        const size_t from = litryn_typography_basis(x->contexts, x->context_count, i,
                                                    (litryn_typography_property)k);
        const size_t to = litryn_typography_basis(y->contexts, y->context_count, j,
                                                  (litryn_typography_property)k);
        const bool in_x = from != SIZE_MAX && from >= x_first;
        const bool in_y = to != SIZE_MAX && to >= y_first;
        if (s->owner.domain != u->owner.domain || s->rank != u->rank ||
            s->contribution != u->contribution || in_x != in_y ||
            (in_x ? from - x_first != to - y_first : from != to))
        {
            return false;
        }
    }
    return true;
}

/* Whether every property's basis found from context a of x is the one found from b of y. */
static bool context_bases_equal(const litryn_evaluated_snapshot *x, size_t a,
                                const litryn_evaluated_snapshot *y, size_t b)
{
    for (size_t k = 0; k < LITRYN_TYPOGRAPHY_PROPERTY_COUNT; ++k)
    {
        if (litryn_typography_basis(x->contexts, x->context_count, a,
                                    (litryn_typography_property)k) !=
            litryn_typography_basis(y->contexts, y->context_count, b,
                                    (litryn_typography_property)k))
        {
            return false;
        }
    }
    return true;
}

/* Whether the contexts [x_first, + count) of x write in their unit the bytes [y_first, + count)
 * of y write in theirs (context_data): the same values and suppliers, a basis inside the unit at
 * the same place in it, any other the same index. A context whose properties record equals the
 * other's writes the same suppliers without walking them when its parent is the other's: inside
 * the unit at the same place, whose bases were compared before it (a parent stands before its
 * child), or outside at the same index, with the same bases found from there, compared once for
 * the parents of a run of contexts. */
static bool context_unit_equal(const litryn_evaluated_snapshot *x, size_t x_first,
                               const litryn_evaluated_snapshot *y, size_t y_first, size_t count)
{
    size_t outside = SIZE_MAX; /* The last outside parent compared, and whether it was equal. */
    bool outside_equal = false;
    for (size_t t = 0; t < count; ++t)
    {
        const size_t i = x_first + t;
        const size_t j = y_first + t;
        if (!context_values_equal(x, i, y, j))
        {
            return false;
        }
        const litryn_typography_context *a = &x->contexts[i];
        const litryn_typography_context *b = &y->contexts[j];
        const bool record =
            a->properties == b->properties || same_properties(a->properties, b->properties);
        if (record && a->parent < i && b->parent < j)
        {
            const bool in_x = a->parent >= x_first;
            if (in_x && b->parent >= y_first && a->parent - x_first == b->parent - y_first)
            {
                continue;
            }
            if (!in_x && a->parent == b->parent && b->parent < y_first)
            {
                if (outside != a->parent)
                {
                    outside = a->parent;
                    outside_equal = context_bases_equal(x, a->parent, y, b->parent);
                }
                if (outside_equal)
                {
                    continue;
                }
            }
        }
        if (!context_suppliers_written_equal(x, i, x_first, y, j, y_first))
        {
            return false;
        }
    }
    return true;
}

litryn_result litryn_snapshot_context_firsts(const litryn_evaluated_view *view,
                                             litryn_vector *firsts)
{
    litryn_evaluated_snapshot v;
    if (!view || !firsts || litryn_evaluated_get(view, &v) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_allocator a = firsts->allocator;
    outline_chunk *o = NULL;
    litryn_result r = outline_make(a, &v, 0, &o);
    r = r == LITRYN_OK ? context_firsts(&v, o, firsts) : r;
    outline_free(a, &v, o);
    return r;
}

litryn_result litryn_snapshot_context_units_match(const litryn_evaluated_view *last,
                                                  const size_t *last_firsts, size_t last_count,
                                                  const litryn_evaluated_view *now,
                                                  const size_t *now_firsts, size_t now_count,
                                                  size_t *match)
{
    litryn_evaluated_snapshot x;
    litryn_evaluated_snapshot y;
    if (!last || !now || (now_count && (!now_firsts || !match)) || (last_count && !last_firsts) ||
        litryn_evaluated_get(last, &x) != LITRYN_OK || litryn_evaluated_get(now, &y) != LITRYN_OK)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    for (size_t k = 0; k < now_count; ++k)
    {
        match[k] = SIZE_MAX;
        const size_t first = now_firsts[k];
        const size_t end = k + 1 < now_count ? now_firsts[k + 1] : y.context_count;
        if (first > end || end > y.context_count)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        /* The same unit, then the one as far from the end. */
        const size_t tries[2] = {k, now_count - k <= last_count ? last_count - (now_count - k)
                                                                : SIZE_MAX};
        for (size_t c = 0; c < 2 && match[k] == SIZE_MAX; ++c)
        {
            const size_t u = tries[c];
            if (u >= last_count || (c && u == k))
            {
                continue;
            }
            const size_t was = last_firsts[u];
            const size_t was_end = u + 1 < last_count ? last_firsts[u + 1] : x.context_count;
            if (was <= was_end && was_end <= x.context_count && was_end - was == end - first &&
                context_unit_equal(&x, was, &y, first, end - first))
            {
                match[k] = u;
            }
        }
    }
    return LITRYN_OK;
}

/* Chunk i's bindings as written: each of its bases less the chunk before's. */
static binding_value binding_of(const outline_chunk *o, size_t i)
{
    const chunk_bases b = o[i].bases;
    const chunk_bases l = i ? o[i - 1].bases : (chunk_bases){0};
    const litryn_u64 now[4] = {b.source, b.occurrence, b.construction, b.context};
    const litryn_u64 was[4] = {l.source, l.occurrence, l.construction, l.context};
    binding_value value = {{0}, 0};
    for (size_t k = 0; k < 4; ++k)
    {
        value.magnitude[k] = now[k] >= was[k] ? now[k] - was[k] : was[k] - now[k];
        value.negative |= now[k] < was[k] ? UINT64_C(1) << k : 0;
    }
    return value;
}

static litryn_result story_chunks(writer *w, const litryn_evaluated_snapshot *v,
                                  const litryn_native_html_story *story, const outline_chunk *o,
                                  story_write *s)
{
    /* Each chunk's bases less the previous chunk's, in units (unit_cut), each unit referred to
     * where the last write's as many units from either end had the same values. The context each
     * unit's first chunk is based on cuts the contexts (contexts_units). */
    raw(w, "\"bindings\":[");
    litryn_vector firsts = {0};
    w->status = w->status == LITRYN_OK ? litryn_vector_init(&firsts, w->bytes.allocator,
                                                            sizeof(size_t), _Alignof(size_t))
                                       : w->status;
    w->status = w->status == LITRYN_OK ? context_firsts(v, o, &firsts) : w->status;
    if (w->status != LITRYN_OK)
    {
        litryn_vector_destroy(&firsts);
        return w->status;
    }
    const size_t count = v->paragraph_count + 1;
    size_t units = 0;
    for (size_t i = 0; i < count; ++i)
    {
        units += o[i].cut;
    }
    const bool keep = w->units && w->pieces;
    binding_value values[UNIT_PARAGRAPHS];
    for (size_t i = 0, k = 0; i < count; ++k)
    {
        /* A unit's chunks [i, end): at most UNIT_PARAGRAPHS (unit_cut). */
        size_t end = i;
        while (!o[end++].cut)
        {
        }
        for (size_t c = i; c < end; ++c)
        {
            values[c - i] = binding_of(o, c);
        }
        litryn_section_unit *same = keep && s->last
                                        ? written_find(&s->last->bindings, &s->last->binding_values,
                                                       k, units, values, end - i)
                                        : NULL;
        const size_t start = at(w);
        unit_begin(w);
        if (same)
        {
            refer_unit(w, same, 3);
        }
        else
        {
            for (size_t c = i; c < end; ++c)
            {
                const chunk_bases b = o[c].bases;
                const chunk_bases last = c ? o[c - 1].bases : (chunk_bases){0};
                raw(w, c > i ? ",[" : "[[");
                difference(w, b.source, last.source);
                raw(w, ",");
                relative(w, b.occurrence, last.occurrence);
                raw(w, ",");
                relative(w, b.construction, last.construction);
                raw(w, ",");
                relative(w, b.context, last.context);
                raw(w, "]");
            }
            raw(w, "],");
        }
        unit_end(w);
        if (keep && s->next)
        {
            unit_keep(w, s, &s->next->bindings, &s->next->binding_values, same, true, start, values,
                      end - i);
        }
        i = end;
    }
    raw(w, "null"); /* Then "],\"chunks\":[" */
    raw(w, "],\"chunks\":[");
    const bool kept = story && story->chunk_units && story->chunk_count == count;
    for (size_t i = 0; i < count; ++i)
    {
        /* Known chunks that are a last segment's units in order: that segment, unread. */
        litryn_section_segment *run = kept ? run_find(w, story->chunk_units + i, count - i) : NULL;
        for (size_t k = 0; run && w->shift && k < run->count; ++k)
        {
            run = chunk_translates(v, i + k, o[i + k].at, o[i + k + 1].at) ? run : NULL;
        }
        if (run)
        {
            run_write(w, run, story->chunk_ranges);
            i += run->count - 1;
            continue;
        }
        const litryn_text_paragraph *p = i < v->paragraph_count ? &v->paragraphs[i] : NULL;
        const chunk_range at = o[i].at;
        const chunk_range end = o[i + 1].at;
        const size_t start = w->bytes.length + w->external;
        litryn_section_unit *known = kept ? story->chunk_units[i] : NULL;
        if (known && (!w->shift || chunk_translates(v, i, at, end)))
        {
            /* Written before for this view, or for one whose chunk is equal: sections refer to its
             * unit, unread. */
            unit_begin(w);
            if (w->units && w->pieces)
            {
                refer_unit(w, known, 3);
            }
            else
            {
                append(w, litryn_section_unit_bytes(known), known->length);
            }
            unit_end(w);
        }
        else
        {
            chunk_data(w, v, p, at.text, end.text, at.item, end.item, at.mapping, end.mapping,
                       &o[i].bases);
        }
        if (story && story->chunk_ranges && w->status == LITRYN_OK)
        {
            const size_t range[2] = {start, w->bytes.length + w->external};
            offsets_push(w, story->chunk_ranges, range, 2);
        }
    }
    raw(w, "null],\"contexts\":[");
    const litryn_result contexts = contexts_units(w, v, firsts.data, firsts.length, story);
    litryn_vector_destroy(&firsts);
    if (contexts != LITRYN_OK)
    {
        return contexts;
    }
    raw(w, "],");
    raw(w, "\"components\":");
    unit_begin(w);
    raw(w, "[");
    components_data(w, v);
    raw(w, "],");
    unit_end(w);
    raw(w, "\"calls\":");
    unit_begin(w);
    raw(w, "[");
    calls_data(w, v);
    raw(w, "]");
    unit_end(w);
    raw(w, "}");
    return w->status;
}

size_t litryn_source_chunk_end(const unsigned char *source, size_t length, size_t at)
{
    size_t end = at;
    while (end < length && end - at < 4096 &&
           !(end >= at + 2 && source[end - 1] == '\n' && source[end - 2] == '\n'))
    {
        ++end;
    }
    return end;
}

/* Source hex as units cut after each blank line, at most 4 KiB: a chunk known before is referred
 * to (litryn_native_html_parts.source_units), the others written. */
static void source_chunks(writer *w, const unsigned char *source, size_t length,
                          const litryn_native_html_parts *native)
{
    raw(w, ",\"sourceChunks\":[");
    const size_t *cuts = native->source_cuts;
    const size_t count = native->source_chunk_count;
    if (cuts && (cuts[0] || cuts[count] != length))
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
        return;
    }
    size_t at = 0;
    for (size_t k = 0; at < length; ++k)
    {
        if (cuts && (k >= count || cuts[k + 1] <= at))
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        litryn_section_segment *run =
            cuts && native->source_units ? run_find(w, native->source_units + k, count - k) : NULL;
        if (run && cuts[k + run->count] > at && cuts[k + run->count] <= length)
        {
            /* Known chunks that are a last segment's units in order: that segment, unread. */
            run_write(w, run, native->source_ranges);
            at = cuts[k + run->count];
            k += run->count - 1;
            continue;
        }
        const size_t end = cuts ? cuts[k + 1] : litryn_source_chunk_end(source, length, at);
        litryn_section_unit *known = cuts && native->source_units ? native->source_units[k] : NULL;
        const size_t start = w->bytes.length + w->external;
        unit_begin(w);
        if (known && w->units && w->pieces)
        {
            refer_unit(w, known, 3);
        }
        else
        {
            hex(w, source + at, end - at);
            raw(w, ",");
        }
        unit_end(w);
        if (native->source_ranges && w->status == LITRYN_OK)
        {
            const size_t range[2] = {start, w->bytes.length + w->external};
            offsets_push(w, native->source_ranges, range, 2);
        }
        at = end;
    }
    raw(w, "null]");
}

/* One edit target: [start, length, component, field], start relative to `base` when chunked
 * (the previous target's end), else absolute. */
static void target_entry(writer *w, const litryn_evaluated_snapshot *v,
                         const litryn_forward_targets *edits, const litryn_forward_target *t,
                         size_t component_base, size_t base)
{
    const litryn_visual_authority authority =
        ((const litryn_visual_authority *)edits->authorities.data)[t->authority];
    raw(w, "[");
    relative(w, t->logical_start, base);
    raw(w, ",");
    number(w, t->logical_length);
    raw(w, ",");
    if (authority.kind == LITRYN_VISUAL_DIRECT_STORY)
    {
        raw(w, "null,");
        hex(w, (const unsigned char *)"story", 5);
    }
    else if (authority.kind == LITRYN_VISUAL_MARGIN_TEXT)
    {
        raw(w, "null,");
        hex(w, (const unsigned char *)(authority.footer ? "footer" : "header"), 6);
    }
    else
    {
        const litryn_evaluated_forward f = v->forwards[authority.scope.forward];
        number(w, component_base + f.component);
        raw(w, ",");
        hex(w, v->bytes + v->fields[f.field].name.offset, v->fields[f.field].name.length);
    }
    raw(w, "]");
}

static void target_data(writer *w, const litryn_evaluated_snapshot *v,
                        const litryn_forward_targets *edits, size_t component_base, bool *first)
{
    size_t hint = 0;
    for (size_t i = 0; i < litryn_forward_target_count(edits); ++i)
    {
        if (!*first)
        {
            raw(w, ",");
        }
        *first = false;
        const litryn_forward_target target = litryn_forward_target_at(edits, &hint, i);
        target_entry(w, v, edits, &target, component_base, 0);
    }
}

/* Passes the paragraphs ending at or before `start` from *paragraph on: whether a unit ends with
 * one of them (story_chunks' cuts). */
static bool targets_pass(const litryn_evaluated_snapshot *v, const outline_chunk *o,
                         size_t *paragraph, size_t start)
{
    bool cut = false;
    while (*paragraph < v->paragraph_count && o[*paragraph + 1].at.text <= start)
    {
        cut = cut || o[*paragraph].cut;
        ++*paragraph;
    }
    return cut;
}

/* Snapshot 5: a story's edit targets in units cut where its bindings are (unit_cut), a target
 * belonging to the paragraph its start lies in, each start relative to the previous target's end
 * (*end, carried across stories), so a typed character changes its own target's unit alone. A
 * unit is referred to where the last write's as many units from either end had the same values. */
static void target_units(writer *w, const litryn_evaluated_snapshot *v, const outline_chunk *o,
                         const litryn_forward_targets *edits, size_t component_base, size_t *end,
                         story_write *s)
{
    size_t hint = 0;
    const litryn_visual_authority *authorities = edits->authorities.data;
    const size_t count = litryn_forward_target_count(edits);
    size_t units = 0;
    size_t paragraph = 0;
    for (size_t i = 0; i < count; ++i)
    {
        units += targets_pass(v, o, &paragraph,
                              litryn_forward_target_at(edits, &hint, i).logical_start) ||
                 !i;
    }
    const bool keep = w->units && w->pieces;
    paragraph = 0;
    if (count)
    {
        (void)targets_pass(v, o, &paragraph,
                           litryn_forward_target_at(edits, &hint, 0).logical_start);
    }
    for (size_t i = 0, k = 0; i < count && w->status == LITRYN_OK; ++k)
    {
        size_t next = i + 1;
        while (next < count &&
               !targets_pass(v, o, &paragraph,
                             litryn_forward_target_at(edits, &hint, next).logical_start))
        {
            ++next;
        }
        /* The unit [i, next): its values, which a forwarded input's target keeps from reuse. */
        s->values.length = 0;
        bool keepable = keep;
        size_t was = *end;
        for (size_t t = i; t < next && keepable; ++t)
        {
            const litryn_forward_target target = litryn_forward_target_at(edits, &hint, t);
            const litryn_visual_authority a = authorities[target.authority];
            const size_t start = target.logical_start;
            const target_value value = {
                start >= was ? start - was : was - start, start < was, target.logical_length,
                a.kind == LITRYN_VISUAL_DIRECT_STORY  ? TARGET_STORY
                : a.kind == LITRYN_VISUAL_MARGIN_TEXT ? (a.footer ? TARGET_FOOTER : TARGET_HEADER)
                                                      : TARGET_FORWARD};
            keepable = value.kind != TARGET_FORWARD &&
                       litryn_vector_append(&s->values, &value, 1) == LITRYN_OK;
            was = start + target.logical_length;
        }
        litryn_section_unit *same = keepable && s->last
                                        ? written_find(&s->last->targets, &s->last->target_values,
                                                       k, units, s->values.data, next - i)
                                        : NULL;
        const size_t start = at(w);
        unit_begin(w);
        if (same)
        {
            refer_unit(w, same, 3);
            *end = was;
        }
        else
        {
            raw(w, "[");
            for (size_t t = i; t < next; ++t)
            {
                raw(w, t > i ? "," : "");
                const litryn_forward_target target = litryn_forward_target_at(edits, &hint, t);
                target_entry(w, v, edits, &target, component_base, *end);
                *end = target.logical_start + target.logical_length;
            }
            raw(w, "],");
        }
        unit_end(w);
        if (keep && s->next)
        {
            unit_keep(w, s, &s->next->targets, &s->next->target_values, same, keepable, start,
                      s->values.data, keepable ? next - i : 0);
        }
        i = next;
    }
}

/* A chunked publication's stories as they are written: each one's outline and write. */
typedef struct story_writes
{
    outline_chunk **outlines;
    story_write *writes;
} story_writes;

static litryn_result
data(writer *w, const litryn_evaluated_snapshot *v, litryn_evaluated_identity identity,
     const litryn_native_html_story *stories, size_t story_count, const unsigned char *source,
     size_t length, const litryn_native_html_parts *native, const story_writes *chunked_writes)
{
    const bool chunked = stories && !native->flat_snapshot;
    raw(w, chunked ? "{\"version\":6," : stories ? "{\"version\":3," : "{\"version\":2,");
    raw(w, "\"native\":{\"resources\":");
    integer(w, native->resource_namespace);
    if (native->story_id)
    {
        raw(w, ",\"story\":");
        hex(w, (const unsigned char *)native->story_id, strlen(native->story_id));
        raw(w, native->overset ? ",\"overset\":true" : ",\"overset\":false");
    }
    raw(w, ",\"publicationWork\":[1");
    for (size_t i = 0; i < 4; ++i)
    {
        raw(w, ",");
        number(w, native->publication_work[i]);
    }
    raw(w, "]");
    raw(w, ",\"packetEncoding\":\"base64-v1\",\"packetLength\":");
    number(w, native->packet_length);

    raw(w, ",\"packet\":");
    if (native->sections)
    {
        raw(w, "null");
    }
    else
    {
        packet_text(w, native, false, NULL);
    }
    raw(w, ",\"relocation\":");
    if (native->relocated)
    {
        raw(w, "[");
        number(w, native->relocation_target);
        raw(w, ",");
        number(w, native->relocation_stop);
        raw(w, "]");
    }
    else
    {
        raw(w, "null");
    }
    raw(w, ",\"relocationFocus\":");
    if (native->relocated && native->relocated_range)
    {
        number(w, native->relocation_focus);
    }
    else
    {
        raw(w, "null");
    }
    raw(w, native->relocated && native->relocation_reveal ? ",\"relocationReveal\":true"
                                                          : ",\"relocationReveal\":false");
    raw(w, ",\"edits\":");
    if (!native->edits && !stories)
    {
        raw(w, "null");
    }
    else
    {
        raw(w, "[");
        bool first = true;
        if (!stories)
        {
            target_data(w, v, native->edits, 0, &first);
        }
        size_t component_base = 0;
        size_t end = 0;
        for (size_t i = 0; i < story_count; ++i)
        {
            litryn_evaluated_snapshot child;
            const litryn_result status = litryn_evaluated_get(stories[i].view, &child);
            if (status != LITRYN_OK)
            {
                return status;
            }
            if (chunked)
            {
                target_units(w, &child, chunked_writes->outlines[i], stories[i].edits,
                             component_base, &end, &chunked_writes->writes[i]);
            }
            else
            {
                target_data(w, &child, stories[i].edits, component_base, &first);
            }
            component_base += child.component_count;
        }
        raw(w, chunked ? "null]" : "]");
    }
    raw(w, "},");
    raw(w, "\"planReuse\":[3");
    for (size_t i = 0; i < 6; ++i)
    {
        raw(w, ",");
        number(w, native->plan_reuse[i]);
    }
    raw(w, "],");
    raw(w, "\"shapeReuse\":[1,");
    number(w, native->shape_reuse[0]);
    raw(w, ",");
    number(w, native->shape_reuse[1]);
    raw(w, "],");
    raw(w, "\"storyReuse\":[1,");
    number(w, native->story_reuse[0]);
    raw(w, ",");
    number(w, native->story_reuse[1]);
    raw(w, "],");
    raw(w, "\"pageReuse\":[1");
    for (size_t i = 0; i < sizeof(native->page_reuse) / sizeof(*native->page_reuse); ++i)
    {
        raw(w, ",");
        number(w, native->page_reuse[i]);
    }
    raw(w, "],");
    raw(w, "\"paragraphEdits\":[1");
    for (size_t i = 0; i < sizeof(native->paragraph_edits) / sizeof(*native->paragraph_edits); ++i)
    {
        raw(w, ",");
        number(w, native->paragraph_edits[i]);
    }
    raw(w, "],");
    raw(w, "\"pendingPages\":[1,");
    number(w, native->pending_pages);
    for (size_t i = 0; i < sizeof(native->stops) / sizeof(*native->stops); ++i)
    {
        raw(w, ",");
        number(w, native->stops[i]);
    }
    raw(w, "],");
    raw(w, "\"optimizerCpu\":[1");
    for (size_t i = 0; i < 4; ++i)
    {
        raw(w, ",");
        integer(w, native->optimizer_cpu[i]);
    }
    raw(w, "],");
    raw(w, "\"publication\":");
    integer(w, identity.publication);
    raw(w, ",\"evaluation\":");
    integer(w, identity.evaluation);
    raw(w, ",\"sourceId\":");
    integer(w, identity.source_id.value);
    raw(w, ",\"revision\":");
    integer(w, identity.revision);
    raw(w, ",\"sourceLength\":");
    integer(w, (litryn_u64)length);
    if (chunked)
    {
        source_chunks(w, source, length, native);
    }
    else
    {
        raw(w, ",\"source\":");
        hex(w, source, length);
    }
    if (!stories)
    {
        raw(w, ",");
        return semantic_data(w, v);
    }
    raw(w, ",\"stories\":[");
    for (size_t i = 0; i < story_count; ++i)
    {
        if (i)
        {
            raw(w, ",");
        }
        litryn_evaluated_snapshot child;
        const litryn_result status = litryn_evaluated_get(stories[i].view, &child);
        if (status != LITRYN_OK)
        {
            return status;
        }
        raw(w, "{\"id\":");
        hex(w, (const unsigned char *)stories[i].id, strlen(stories[i].id));
        raw(w, ",\"evaluation\":");
        integer(w, stories[i].retained ? identity.evaluation : child.identity.evaluation);
        raw(w, ",\"targets\":");
        number(w, litryn_forward_target_count(stories[i].edits));
        raw(w, stories[i].overset ? ",\"overset\":true," : ",\"overset\":false,");
        w->shift = stories[i].retained ? stories[i].shift : 0;
        const litryn_result rendered =
            chunked ? story_chunks(w, &child, &stories[i], chunked_writes->outlines[i],
                                   &chunked_writes->writes[i])
                    : semantic_data(w, &child);
        w->shift = 0;
        if (rendered != LITRYN_OK)
        {
            return rendered;
        }
    }
    raw(w, "]}");
    return w->status;
}

/* Each story's outline and write for a chunked snapshot; with keep (sections that refer to
 * units), what its last write left and a record for what this one leaves, where asked. */
static litryn_result writes_begin(litryn_allocator a, const litryn_native_html_story *stories,
                                  size_t count, bool keep, story_writes *out)
{
    *out = (story_writes){0};
    if (!count)
    {
        return LITRYN_OK;
    }
    litryn_result r = litryn_allocate(a, count * sizeof(*out->outlines), _Alignof(outline_chunk *),
                                      (void **)&out->outlines);
    if (r == LITRYN_OK)
    {
        r = litryn_allocate(a, count * sizeof(*out->writes), _Alignof(story_write),
                            (void **)&out->writes);
        if (r != LITRYN_OK)
        {
            litryn_deallocate(a, out->outlines, count * sizeof(*out->outlines),
                              _Alignof(outline_chunk *));
            out->outlines = NULL;
        }
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        out->outlines[i] = NULL;
        out->writes[i] = (story_write){.last = keep ? stories[i].written : NULL};
    }
    for (size_t i = 0; r == LITRYN_OK && i < count; ++i)
    {
        const litryn_native_html_story *story = &stories[i];
        litryn_evaluated_snapshot v;
        r = litryn_evaluated_get(story->view, &v);
        r = r == LITRYN_OK
                ? outline_make(a, &v, story->retained ? story->shift : 0, &out->outlines[i])
                : r;
        r = r == LITRYN_OK ? litryn_vector_init(&out->writes[i].values, a, sizeof(target_value),
                                                _Alignof(target_value))
                           : r;
        /* A record that cannot be made costs the next write its reuse alone. */
        if (r == LITRYN_OK && keep && story->writing && story->made &&
            written_create(story->written_allocator, &out->writes[i].next) == LITRYN_OK)
        {
            out->writes[i].made = story->made;
        }
        else
        {
            out->writes[i].next = NULL;
        }
    }
    return r;
}

/* What each story's write leaves: its record when the whole output was written and the record
 * kept everything, else none (and no unit it made listed). */
static void writes_end(litryn_allocator a, const litryn_native_html_story *stories, size_t count,
                       story_writes *ws, bool written)
{
    for (size_t i = 0; ws->writes && i < count; ++i)
    {
        story_write *s = &ws->writes[i];
        litryn_evaluated_snapshot v;
        if (ws->outlines[i] && litryn_evaluated_get(stories[i].view, &v) == LITRYN_OK)
        {
            outline_free(a, &v, ws->outlines[i]);
        }
        litryn_vector_destroy(&s->values);
        if (s->next && (!written || s->next->failed))
        {
            litryn_snapshot_written_drop(s->next);
            s->next = NULL;
            s->made->length = 0;
        }
        if (stories[i].writing)
        {
            *stories[i].writing = s->next;
        }
    }
    if (ws->writes)
    {
        litryn_deallocate(a, ws->writes, count * sizeof(*ws->writes), _Alignof(story_write));
        litryn_deallocate(a, ws->outlines, count * sizeof(*ws->outlines),
                          _Alignof(outline_chunk *));
    }
}

/* The length of page's paint standing outside svg, or zero. */
static size_t external_paint(const litryn_native_html_parts *native, size_t page)
{
    return native->external_paint && native->external_paint[page]
               ? native->external_paint_lengths[page]
               : 0;
}

/* The svg, with each page's paint it leaves out in place: a piece, or copied without pieces. */
static void svg_write(writer *w, const litryn_native_html_parts *native)
{
    if (w->held && !native->external_paint)
    {
        refer(w, native->svg, native->svg_length, 0);
        return;
    }
    size_t from = 0;
    for (size_t i = 0; native->external_paint && i + 1 < native->page_span_count; i += 2)
    {
        const size_t page = i / 2;
        const unsigned char *paint = native->external_paint[page];
        /* An empty paint, a blank page's, is no piece: one would stand where a unit starts. */
        if (!paint || !native->external_paint_lengths[page])
        {
            continue;
        }
        const size_t start = native->page_spans[i];
        if (start < from || start != native->page_spans[i + 1] || start > native->svg_length)
        {
            w->status = LITRYN_ERROR_INVALID_ARGUMENT;
            return;
        }
        append(w, native->svg + from, start - from);
        from = start;
        const size_t length = native->external_paint_lengths[page];
        if (w->pieces && !w->skip && w->status == LITRYN_OK)
        {
            if (length > w->cap - at(w) - w->skipped)
            {
                w->status = LITRYN_ERROR_LIMIT;
                return;
            }
            const bool held = native->held_groups && native->held_groups[page];
            const litryn_section_piece piece = {.at = at(w),
                                                .length = length,
                                                .unit = page,
                                                .bytes = held ? NULL : paint,
                                                .kind = held ? LITRYN_SECTION_GROUP_PIECE : 1u};
            piece_push(w, w->pieces, &piece);
            w->external += length;
        }
        else
        {
            append(w, paint, length);
        }
    }
    append(w, native->svg + from, native->svg_length - from);
}

/* Partition of body, snapshot, packet and page table into reuse units, big-endian u64 pairs of
 * kind and length: 0 never reused; 1 the outline definitions, a file's picture definition or a
 * page's paint around its lines; 2 a packet unit; 3 a snapshot unit; 4 the page table, the last
 * unit; 5 a line of a page's paint. The publication's segments say which entries stand for the
 * bytes of units kept from another publication. Bytes between units that hold none (kind 0,
 * empty) have no entry: they are neither reused nor counted, and about one stood before every
 * snapshot unit. */
static bool directory_entry(writer *w, unsigned kind, size_t length)
{
    if (!kind && !length)
    {
        return false;
    }
    unsigned char entry[LITRYN_SECTIONS_ENTRY];
    litryn_section_directory_entry(entry, kind, length);
    append(w, entry, sizeof(entry));
    return true;
}

/* Where the directory stands: its entries so far and the logical offset they reach. */
typedef struct directory_place
{
    size_t entries, at;
} directory_place;

static void group_push(writer *w, litryn_vector *groups, directory_place from, directory_place to,
                       bool held)
{
    const litryn_section_group group = {from.entries, from.at, to.entries - from.entries,
                                        to.at - from.at, held};
    if (groups && w->status == LITRYN_OK)
    {
        w->status = litryn_vector_push(groups, &group, sizeof(group));
    }
}

static void directory_write(writer *w, const litryn_native_html_parts *native, size_t svg_start,
                            size_t body_end, size_t data_end, const litryn_vector *packet_ends,
                            const litryn_vector *units, size_t page_table)
{
    size_t at = LITRYN_SECTIONS_HEADER;
    size_t entries = 0;
    size_t walked = 0; /* Pages and packet pages whose entries are the last sections'. */
    if (native->definitions[1] > native->definitions[0])
    {
        const size_t start = svg_start + native->definitions[0];
        const size_t end = svg_start + native->definitions[1];
        entries += directory_entry(w, 0, start - at);
        entries += directory_entry(w, 1, end - start);
        at = end;
    }
    for (size_t i = 0; native->image_spans && i + 1 < native->image_span_count; i += 2)
    {
        const size_t start = svg_start + native->image_spans[i];
        const size_t end = svg_start + native->image_spans[i + 1];
        entries += directory_entry(w, 0, start - at);
        entries += directory_entry(w, 1, end - start);
        at = end;
    }
    litryn_vector *groups = native->groups;
    size_t outside = 0; /* Paint before this page standing outside svg. */
    size_t cut = 0;
    const bool *held = groups ? native->held_groups : NULL;
    for (size_t i = 0; i + 1 < native->page_span_count; i += 2)
    {
        const size_t start = svg_start + native->page_spans[i] + outside;
        outside += external_paint(native, i / 2);
        const size_t end = svg_start + native->page_spans[i + 1] + outside;
        entries += directory_entry(w, 0, start - at);
        at = start;
        const directory_place from = {entries, at};
        const size_t cuts_end = native->paint_cuts ? native->paint_cut_ends[i / 2] : 0;
        if (held && held[i / 2])
        {
            /* Its paint's entries are the last sections'. */
            ++walked;
            cut = cuts_end > cut ? cuts_end : cut;
            at = end;
            group_push(w, groups, from, (directory_place){entries, at}, true);
            continue;
        }
        /* Its lines, each a unit, and what stands around them. */
        for (; cut < cuts_end; ++cut)
        {
            const size_t line = start + native->paint_cuts[2 * cut];
            const size_t line_end = start + native->paint_cuts[2 * cut + 1];
            if (line < at || line_end <= line || line_end > end)
            {
                w->status = LITRYN_ERROR_INVALID_ARGUMENT;
                return;
            }
            entries += directory_entry(w, 1, line - at);
            entries += directory_entry(w, 5, line_end - line);
            at = line_end;
        }
        entries += directory_entry(w, 1, end - at);
        at = end;
        group_push(w, groups, from, (directory_place){entries, at}, false);
    }
    entries += directory_entry(w, 0, body_end - at);
    at = body_end;
    const size_t *ranges = units->data;
    const litryn_section_piece *piece = w->pieces ? w->pieces->data : NULL;
    const size_t piece_count = piece ? w->pieces->length : 0;
    size_t k = 0;
    for (size_t i = 0; i + 1 < units->length; i += 2)
    {
        entries += directory_entry(w, 0, ranges[i] - at);
        while (k < piece_count && piece[k].at < ranges[i])
        {
            ++k;
        }
        /* A run's entries are its segment's. */
        if (!w->runs || k == piece_count || piece[k].at != ranges[i] ||
            piece[k].kind != LITRYN_SECTION_RUN_PIECE)
        {
            entries += directory_entry(w, 3, ranges[i + 1] - ranges[i]);
        }
        at = ranges[i + 1];
    }
    entries += directory_entry(w, 0, data_end - at);
    const size_t *ends = packet_ends->data;
    const size_t *first = groups ? native->packet_page_first : NULL;
    const size_t pages = native->page_span_count / 2;
    size_t page = 0;
    directory_place from = {0, 0};
    size_t previous = 0;
    for (size_t i = 0; i < packet_ends->length; ++i)
    {
        /* A page's units: its head, then its lines (after the table and the components). */
        if (first && page < pages && i == first[page] + 2)
        {
            from = (directory_place){entries, data_end + previous};
            if (held && held[pages + page])
            {
                /* Its entries are the last sections'. */
                ++walked;
                i = first[page + 1] + 2 - 1;
                previous = i < packet_ends->length ? ends[i] : previous;
                group_push(w, groups, from, (directory_place){entries, data_end + previous}, true);
                ++page;
                continue;
            }
        }
        entries += directory_entry(w, 2, ends[i] - previous);
        previous = ends[i];
        if (first && page < pages && i + 1 == first[page + 1] + 2)
        {
            group_push(w, groups, from, (directory_place){entries, data_end + previous}, false);
            ++page;
        }
    }
    if (first && page != pages)
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    entries += directory_entry(w, 4, page_table);
    if (native->counted)
    {
        native->counted->encoded = litryn_stage_sum(native->counted->encoded, entries);
        native->counted->walked = litryn_stage_sum(native->counted->walked, walked);
    }
}

/* The page table (PUBLISHING "Update transport"): big-endian u64 page count and run count, then
 * per run of pages in one state a u64 page count and the u64 state word: bit 0 exact, else
 * pending; bit 2 pending with no paint, drawn blank (litryn_native_html_parts.page_states). A
 * document whose pages are all exact is one run. */
static void be64(unsigned char *at, litryn_u64 value)
{
    for (size_t j = 8; j > 0; --j)
    {
        at[j - 1] = (unsigned char)(value & 255);
        value >>= 8;
    }
}

static unsigned page_word(const litryn_native_html_parts *native, size_t i)
{
    const unsigned state =
        native->pending_pages && native->page_states ? native->page_states[i] : 0u;
    return (state & 1u ? 0u : 1u) | (state & 2u ? 4u : 0u);
}

static size_t page_table_write(writer *w, const litryn_native_html_parts *native)
{
    const size_t pages = native->page_spans ? native->page_span_count / 2 : native->pages;
    size_t runs = 0;
    for (size_t i = 0; i < pages; ++i)
    {
        runs += !i || page_word(native, i) != page_word(native, i - 1);
    }
    unsigned char head[16];
    be64(head, pages);
    be64(head + 8, runs);
    append(w, head, sizeof(head));
    for (size_t i = 0; i < pages;)
    {
        const unsigned word = page_word(native, i);
        size_t end = i + 1;
        while (end < pages && page_word(native, end) == word)
        {
            ++end;
        }
        unsigned char run[16];
        be64(run, end - i);
        be64(run + 8, word);
        append(w, run, sizeof(run));
        i = end;
    }
    return sizeof(head) + runs * 16;
}

static litryn_result html(litryn_allocator allocator, const litryn_evaluated_view *view,
                          const unsigned char *source, size_t source_length, size_t output_cap,
                          litryn_vector *out, const litryn_native_html_parts *native,
                          litryn_evaluated_identity identity,
                          const litryn_native_html_story *stories, size_t story_count)
{
    if (!out || output_cap == 0 || (source_length != 0 && source == NULL))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_evaluated_snapshot v = {0};
    litryn_result status = LITRYN_OK;
    /* A publication with no story has neither stories nor a view; it is still a document. */
    if (!stories)
    {
        status = litryn_evaluated_get(view, &v);
        if (status != LITRYN_OK)
        {
            return status;
        }
        identity = v.identity;
    }
    if (source_length != identity.source_length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    writer w = {.cap = output_cap, .status = LITRYN_OK};
    status = litryn_vector_init(&w.bytes, allocator, 1, 1);
    if (status == LITRYN_OK && native && native->expected_length)
    {
        /* The last output's size and a margin: an edit that adds a few bytes would otherwise grow
         * the whole buffer by half, copying it, at the end of the write. */
        const size_t expected = native->expected_length;
        const size_t margin = expected / 64 > 65536 ? expected / 64 : 65536;
        const size_t wanted = expected > SIZE_MAX - margin ? SIZE_MAX : expected + margin;
        status = litryn_vector_reserve_exact(&w.bytes, wanted < output_cap ? wanted : output_cap);
        if (status != LITRYN_OK)
        {
            litryn_vector_destroy(&w.bytes);
        }
    }
    if (status != LITRYN_OK)
    {
        return status;
    }
    const bool sections = native->sections;
    if (!sections && native->pieces && native->held)
    {
        w.pieces = native->pieces;
        w.held = native->held;
    }
    size_t svg_start = 0;
    size_t body_end = 0;
    size_t data_end = 0;
    size_t packet_end = 0;
    size_t complete_size = 0;
    litryn_vector packet_ends = {0};
    litryn_vector units = {0};
    if (sections)
    {
        status = litryn_vector_init(&packet_ends, allocator, sizeof(size_t), _Alignof(size_t));
        if (status == LITRYN_OK)
        {
            status = litryn_vector_init(&units, allocator, sizeof(size_t), _Alignof(size_t));
        }
        if (status != LITRYN_OK)
        {
            litryn_vector_destroy(&packet_ends);
            litryn_vector_destroy(&w.bytes);
            return status;
        }
        w.units = &units;
        w.pieces = native->pieces;
        w.runs = w.pieces ? native->runs : NULL;
        static const unsigned char header[LITRYN_SECTIONS_HEADER] = "LITRYNU3";
        if (output_cap < sizeof(header))
        {
            litryn_vector_destroy(&packet_ends);
            litryn_vector_destroy(&units);
            litryn_vector_destroy(&w.bytes);
            return LITRYN_ERROR_LIMIT;
        }
        append(&w, header, sizeof(header));
        w.skip = true;
    }
    raw(&w, "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><meta "
            "http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src "
            "'unsafe-inline'");
    raw(&w, " 'self' 'wasm-unsafe-eval'; connect-src 'self';");
    raw(&w, " style-src 'unsafe-inline'; img-src data:; font-src 'none'; base-uri 'none'; "
            "form-action 'none'\"><meta name=\"viewport\" "
            "content=\"width=device-width\"><title>Litryn preview</title><style>");
    for (size_t i = 0; i < sizeof(litryn_preview_css) / sizeof(*litryn_preview_css); ++i)
    {
        raw(&w, litryn_preview_css[i]);
    }
    raw(&w, "#document "
            "section[data-page]{background:white;margin:32px;padding:24px;width:max-content}"
            /* A spread's pages side by side (LANGUAGE §7), each still its own section: the
             * text_svg spread place in custom properties, margins collapsing to it. */
            "#document section[data-spread]{position:relative;padding:0;left:var(--spread-left)}"
            "#document section[data-spread=first],#document "
            "section[data-spread=next]{margin-bottom:0}#document "
            "section[data-spread=first]{margin-top:calc(32px + var(--spread-rise))}#document "
            "section[data-spread=next],#document "
            "section[data-spread=last]{margin-top:var(--spread-rise)}#document "
            "section[data-spread=last]{margin-bottom:calc(32px + var(--spread-tail))}"
            /* The editor centres the box around a spread's pages, or starts it at the left edge
             * when it is wider than the pane, so that every page can be scrolled to. */
            "html[data-litryn-editor] #document "
            "section[data-spread]{left:0;margin-left:calc(max(0px,50% - var(--spread-half)) + "
            "var(--spread-left));margin-right:0}"
            "html[data-litryn-editor] #document "
            "section[data-spread=first]{margin-top:calc(24px + var(--spread-rise))}"
            "html[data-litryn-editor] #document "
            "section[data-spread=next],html[data-litryn-editor] #document "
            "section[data-spread=last]{margin-top:var(--spread-rise)}html[data-litryn-editor] "
            "#document section[data-spread=last]{margin-bottom:calc(24px + "
            "var(--spread-tail))}html[data-litryn-editor] #document "
            "section[data-spread=first],html[data-litryn-editor] #document "
            "section[data-spread=next]{margin-bottom:0}#"
            "document "
            "svg.page{overflow:visible;display:block}"
            /* In the editor the page's paper alone is white: what stands off it is drawn on the
             * pasteboard round it, where it is selected and dragged back. */
            "html[data-litryn-editor] #document section[data-page]{background:transparent}"
            ".native-highlight{fill:#ffbf0080;stroke:none;"
            "pointer-events:none}");
    /* A problem's mark: its stand-in boxed in the problem colour (LANGUAGE "Problems and their
     * stand-ins"), over the page and never in output. */
    char mark[128];
    (void)snprintf(mark, sizeof(mark),
                   ".native-problem{fill:#%06X1f;stroke:#%06X;stroke-width:1px;"
                   "vector-effect:non-scaling-stroke;pointer-events:none}",
                   (unsigned)LITRYN_PROBLEM_COLOR, (unsigned)LITRYN_PROBLEM_COLOR);
    raw(&w, mark);
    raw(&w, "</style>");
    w.skip = false;
    raw(&w, "<header>");
    if (stories)
    {
        raw(&w, "Live publication — native pages and story composition");
    }
    else if (native->story_id)
    {
        raw(&w, native->overset ? "Selected story — overset text is not painted"
                                : "Selected story — native frame layout");
    }
    else
    {
        raw(&w, native->edits ? "Native visual edit reference — in-memory source — SVG outlines; "
                                "forwarded Text caret/range editing"
                              : "Native document — read-only inspection — SVG outlines");
    }
    raw(&w, "</header><main><article id=\"document\" tabindex=\"0\" aria-label=\"Read-only "
            "evaluated document\">");
    svg_start = at(&w);
    if (w.status == LITRYN_OK)
    {
        svg_write(&w, native);
    }

    raw(&w,
        "</article><aside><h1>Component inspection</h1><p>Native evaluation is finished. "
        "Inspection never executes Lua.</p><button id=\"clear\">Clear selection</button><nav "
        "id=\"components\" aria-label=\"Component occurrences\"></nav><section id=\"inspector\" "
        "aria-live=\"polite\"></section><pre id=\"source\" "
        "tabindex=\"0\"></pre></aside></main>");
    body_end = at(&w);
    w.skip = sections;
    raw(&w, "<script type=\"application/json\" id=\"snapshot\">");
    w.skip = false;
    story_writes writes = {0};
    const bool chunked = stories && !native->flat_snapshot;
    if (status == LITRYN_OK && chunked)
    {
        status = writes_begin(allocator, stories, story_count, sections && w.pieces, &writes);
    }
    if (status == LITRYN_OK)
    {
        status =
            data(&w, &v, identity, stories, story_count, source, source_length, native, &writes);
    }
    if (chunked)
    {
        writes_end(allocator, stories, story_count, &writes,
                   status == LITRYN_OK && w.status == LITRYN_OK);
    }
    data_end = at(&w);
    if (sections)
    {
        packet_text(&w, native, true, &packet_ends);
    }
    packet_end = at(&w);
    w.skip = sections;
    raw(&w, "</script><script>");
    for (size_t i = 0; i < sizeof(litryn_native_js) / sizeof(*litryn_native_js); ++i)
    {
        raw(&w, litryn_native_js[i]);
    }
    for (size_t i = 0; i < sizeof(litryn_preview_js) / sizeof(*litryn_preview_js); ++i)
    {
        raw(&w, litryn_preview_js[i]);
    }
    raw(&w, "</script></html>");
    if (sections && w.status == LITRYN_OK)
    {
        const size_t binary_length = packet_end - data_end;
        const size_t encoded = ((binary_length + 2) / 3) * 4;
        /* Complete HTML uses quoted base64 instead of null + binary bytes. */
        const size_t base = data_end - LITRYN_SECTIONS_HEADER + w.skipped;
        if (base > w.cap - LITRYN_SECTIONS_HEADER ||
            encoded - 2 > w.cap - LITRYN_SECTIONS_HEADER - base)
        {
            w.status = LITRYN_ERROR_LIMIT;
        }
        else
        {
            complete_size = base + encoded - 2;
        }
    }
    size_t directory = 0;
    if (status == LITRYN_OK && sections && w.status == LITRYN_OK)
    {
        w.skip = false;
        const size_t page_table = page_table_write(&w, native);
        const size_t before = w.bytes.length;
        directory_write(&w, native, svg_start, body_end, data_end, &packet_ends, &units,
                        page_table);
        directory = w.bytes.length - before;
    }
    litryn_vector_destroy(&packet_ends);
    litryn_vector_destroy(&units);
    if (status == LITRYN_OK)
    {
        status = w.status;
    }
    if (status == LITRYN_OK)
    {
        if (sections)
        {
            const size_t lengths[] = {body_end - LITRYN_SECTIONS_HEADER, data_end - body_end,
                                      packet_end - data_end, complete_size, directory};
            unsigned char *header = w.bytes.data;
            for (size_t i = 0; i < 5; ++i)
            {
                litryn_u64 value = lengths[i];
                for (size_t j = 8; j > 0; --j)
                {
                    header[8 + i * 8 + j - 1] = (unsigned char)(value & 255);
                    value >>= 8;
                }
            }
        }
        *out = w.bytes;
    }
    else
    {
        litryn_vector_destroy(&w.bytes);
    }
    return status;
}

static litryn_result target_check(const litryn_evaluated_view *v,
                                  const litryn_forward_targets *edits, const char *story_id)
{
    if (edits)
    {
        const litryn_forward_targets *t = edits;
        litryn_evaluated_snapshot snapshot;
        litryn_result status = litryn_evaluated_get(v, &snapshot);
        if (status != LITRYN_OK)
        {
            return status;
        }
        if (t->view != v || t->authorities.element_size != sizeof(litryn_visual_authority) ||
            t->authorities.length > t->authorities.capacity ||
            (t->authorities.length && !t->authorities.data))
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        size_t hint = 0;
        for (size_t i = 0; i < litryn_forward_target_count(t); ++i)
        {
            const litryn_forward_target target = litryn_forward_target_at(t, &hint, i);
            if (target.authority >= t->authorities.length ||
                target.logical_start > snapshot.text_length ||
                target.logical_length > snapshot.text_length - target.logical_start)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
            const litryn_visual_authority authority =
                ((const litryn_visual_authority *)t->authorities.data)[target.authority];
            if (authority.kind == LITRYN_VISUAL_FORWARD_INPUT)
            {
                if (authority.scope.forward >= snapshot.forward_count ||
                    snapshot.forwards[authority.scope.forward].field >= snapshot.field_count)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else if (authority.kind == LITRYN_VISUAL_DIRECT_STORY ||
                     authority.kind == LITRYN_VISUAL_MARGIN_TEXT)
            {
                if (!story_id || !snapshot.story_source)
                {
                    return LITRYN_ERROR_INVALID_ARGUMENT;
                }
            }
            else
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_evaluated_native_html(litryn_allocator a, const litryn_evaluated_view *v,
                                           const unsigned char *s, size_t source_length,
                                           const litryn_native_html_parts *parts, size_t cap,
                                           litryn_vector *out)
{
    if (!parts || !parts->packet || !parts->packet_length || (!parts->svg && parts->svg_length) ||
        !parts->resource_namespace)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if ((parts->story_id && !*parts->story_id) || (parts->overset && !parts->story_id))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const litryn_result checked = target_check(v, parts->edits, parts->story_id);
    if (checked != LITRYN_OK)
    {
        return checked;
    }
    return html(a, v, s, source_length, cap, out, parts, (litryn_evaluated_identity){0}, NULL, 0);
}

litryn_result litryn_evaluated_publication_html(
    litryn_allocator a, litryn_evaluated_identity identity, const litryn_native_html_story *stories,
    size_t count, const unsigned char *source, size_t length, const litryn_native_html_parts *parts,
    size_t cap, litryn_vector *out)
{
    if (!stories || !parts || !parts->packet || !parts->packet_length ||
        (!parts->svg && parts->svg_length) || !parts->resource_namespace || parts->story_id ||
        parts->edits || parts->overset || !identity.publication || !identity.evaluation ||
        !identity.source_id.value || !identity.revision || identity.source_length != length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    size_t components = 0;
    size_t targets = 0;
    size_t text = 0;
    size_t paragraphs = 0;
    size_t items = 0;
    size_t mappings = 0;
    size_t calls = 0;
    size_t contexts = 0;
    const litryn_source *owner = NULL;
    const litryn_authored_result *authored = NULL;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_native_html_story *story = &stories[i];
        if (!story->id || !*story->id || !story->edits)
        {
            return LITRYN_ERROR_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < i; ++j)
        {
            if (!strcmp(story->id, stories[j].id) || story->view == stories[j].view)
            {
                return LITRYN_ERROR_INVALID_ARGUMENT;
            }
        }
        litryn_evaluated_snapshot v;
        litryn_result r = litryn_evaluated_get(story->view, &v);
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* Every current story shares one owner. */
        if (!v.story_source || !v.story_authored ||
            v.identity.source_id.value != identity.source_id.value ||
            (!story->retained &&
             (v.identity.publication != identity.publication ||
              v.identity.revision != identity.revision || v.identity.source_length != length ||
              (owner && (v.story_source != owner || v.story_authored != authored)))))
        {
            return LITRYN_ERROR_REVISION_MISMATCH;
        }
        if (!story->retained)
        {
            owner = v.story_source;
            authored = v.story_authored;
        }
        r = target_check(story->view, story->edits, story->id);
        if (r != LITRYN_OK)
        {
            return r;
        }
/* No fixed ceiling on a publication's counts (DEVELOPMENT "No artificial limits"): summing them
 * must only not wrap. */
#define COUNT(total, n, limit) \
    do \
    { \
        if ((n) > (limit) - (total)) \
        { \
            return LITRYN_ERROR_LIMIT; \
        } \
        (total) += (n); \
    } while (0)
        COUNT(components, v.component_count, SIZE_MAX);
        COUNT(targets, litryn_forward_target_count(story->edits), SIZE_MAX);
        COUNT(text, v.text_length, SIZE_MAX);
        COUNT(paragraphs, v.paragraph_count, SIZE_MAX);
        COUNT(items, v.item_count, SIZE_MAX);
        COUNT(mappings, v.mapping_count, SIZE_MAX);
        COUNT(calls, v.call_count, SIZE_MAX);
        COUNT(contexts, v.context_count, SIZE_MAX);
#undef COUNT
    }
    return html(a, NULL, source, length, cap, out, parts, identity, stories, count);
}
