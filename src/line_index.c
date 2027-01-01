#include "line_index.h"
#include "utf8.h"

static const size_t *entries(const litryn_vector *v)
{
    return v->data;
}

/* How many of the ascending `v` are below `limit`. */
static size_t below(const litryn_vector *v, size_t limit)
{
    size_t low = 0;
    for (size_t high = v->length; low < high;)
    {
        const size_t middle = low + (high - low) / 2;
        if (entries(v)[middle] < limit)
        {
            low = middle + 1;
        }
        else
        {
            high = middle;
        }
    }
    return low;
}

/* A source read forward, a part at a time. */
typedef struct reading
{
    const litryn_source *source;
    size_t length; /* The source's. */
    size_t at, held;
    unsigned char bytes[1024];
} reading;

/* The bytes from `at` on, at least `count` of them unless the source ends before: *left how many
 * are held. */
static litryn_result ahead(reading *p, size_t at, size_t count, const unsigned char **bytes,
                           size_t *left)
{
    const size_t more = p->length - at;
    const size_t wanted = more < count ? more : count;
    if (at < p->at || p->held < wanted || at - p->at > p->held - wanted)
    {
        const size_t part = more < sizeof(p->bytes) ? more : sizeof(p->bytes);
        const litryn_result r =
            litryn_source_copy(p->source, litryn_source_revision(p->source), at, part, p->bytes);
        if (r != LITRYN_OK)
        {
            return r;
        }
        p->at = at;
        p->held = part;
    }
    *bytes = p->bytes + (at - p->at);
    *left = p->held - (at - p->at);
    return LITRYN_OK;
}

/* The lines that start in [from, to], `from` above zero: after an LF, and after a CR that no LF
 * follows. Adds how many there are to *count, and each to the end of `out` unless it is NULL;
 * *last is where the last of them starts, untouched when there is none. */
static litryn_result find(reading *p, size_t from, size_t to, litryn_vector *out, size_t *count,
                          size_t *last)
{
    litryn_result r = LITRYN_OK;
    size_t part = 0;
    for (size_t at = from; r == LITRYN_OK && at <= to; at += part)
    {
        const unsigned char *b = NULL;
        size_t left = 0;
        r = ahead(p, at - 1, 2, &b, &left);
        /* A CR that is the last byte held may have its LF after it. */
        const size_t known = left - (at - 1 + left < p->length);
        part = to - at < known ? to - at + 1 : known;
        for (size_t i = 0; r == LITRYN_OK && i < part; ++i)
        {
            if (b[i] == '\n' || (b[i] == '\r' && (i + 1 == left || b[i + 1] != '\n')))
            {
                ++*count;
                *last = at + i;
                r = out ? litryn_vector_append(out, last, 1) : r;
            }
        }
    }
    return r;
}

void litryn_line_column(const litryn_source *source, size_t byte, size_t *line, size_t *column)
{
    reading p = {.source = source, .length = litryn_source_length(source)};
    const size_t to = byte < p.length ? byte : p.length;
    size_t before = 0;
    size_t start = 0;
    (void)find(&p, 1, to, NULL, &before, &start);
    *line = before + 1;
    *column = to - start + 1;
}

litryn_result litryn_line_index_create(litryn_allocator allocator, const litryn_source *source,
                                       litryn_line_index *out)
{
    litryn_line_index made = {.length = litryn_source_length(source)};
    litryn_result r = litryn_vector_init(&made.before, allocator, sizeof(size_t), _Alignof(size_t));
    r = r == LITRYN_OK
            ? litryn_vector_init(&made.after, allocator, sizeof(size_t), _Alignof(size_t))
            : r;
    r = r == LITRYN_OK ? litryn_vector_append(&made.before, &(size_t){0}, 1) : r;
    reading p = {.source = source, .length = made.length};
    size_t count = 0;
    size_t last = 0;
    r = r == LITRYN_OK ? find(&p, 1, made.length, &made.before, &count, &last) : r;
    if (r != LITRYN_OK)
    {
        litryn_line_index_destroy(&made);
        return r;
    }
    *out = made;
    return LITRYN_OK;
}

void litryn_line_index_destroy(litryn_line_index *index)
{
    litryn_vector_destroy(&index->before);
    litryn_vector_destroy(&index->after);
    *index = (litryn_line_index){0};
}

/* Leaves the starts below `from` before the gap and those past `to` after it, and drops the
 * others. Each vector has room for them all. */
static void part_at(litryn_line_index *index, size_t from, size_t to)
{
    size_t *before = index->before.data;
    size_t *after = index->after.data;
    const size_t length = index->length;
    /* Only the starts between the gap and the change move, so one of the two loops is empty. */
    const size_t kept = below(&index->before, from);
    const size_t near = below(&index->after, length - to);
    const size_t later = index->before.length - below(&index->before, to + 1);
    const size_t earlier = index->after.length - below(&index->after, length - from + 1);
    for (size_t i = 0; i < earlier; ++i)
    {
        before[kept + i] = length - after[index->after.length - 1 - i];
    }
    for (size_t i = 0; i < later; ++i)
    {
        after[near + i] = length - before[index->before.length - 1 - i];
    }
    index->before.length = kept + earlier;
    index->after.length = near + later;
}

litryn_result litryn_line_index_update(litryn_line_index *index, const litryn_source *source,
                                       const litryn_text_transition *t)
{
    reading p = {.source = source, .length = litryn_source_length(source)};
    size_t count = litryn_line_index_count(index);
    size_t last = 0;
    /* Everything that may fail comes first: how many lines start in the new bytes, and room for
     * them all on either side of the gap. */
    for (size_t pass = 0; pass < 2; ++pass)
    {
        size_t added = 0;
        size_t removed = 0;
        for (size_t i = 0; i < t->count; ++i)
        {
            const litryn_text_change c = t->changes[i];
            const size_t start = c.old_start + added - removed;
            const size_t from = start ? start : 1;
            if (pass)
            {
                part_at(index, from, start + c.old_length);
                index->length += c.new_length;
                index->length -= c.old_length;
            }
            const litryn_result r =
                find(&p, from, start + c.new_length, pass ? &index->before : NULL, &count, &last);
            if (r != LITRYN_OK)
            {
                return r;
            }
            added += c.new_length;
            removed += c.old_length;
        }
        litryn_result r = pass ? LITRYN_OK : litryn_vector_reserve(&index->before, count);
        r = r == LITRYN_OK && !pass ? litryn_vector_reserve(&index->after, count) : r;
        if (r != LITRYN_OK)
        {
            return r;
        }
    }
    return LITRYN_OK;
}

size_t litryn_line_index_count(const litryn_line_index *index)
{
    return index->before.length + index->after.length;
}

size_t litryn_line_index_start(const litryn_line_index *index, size_t line)
{
    return line < index->before.length
               ? entries(&index->before)[line]
               : index->length - entries(&index->after)[litryn_line_index_count(index) - 1 - line];
}

size_t litryn_line_index_line(const litryn_line_index *index, size_t byte)
{
    const size_t before = below(&index->before, byte + 1);
    return before < index->before.length
               ? before - 1
               : litryn_line_index_count(index) - 1 - below(&index->after, index->length - byte);
}

/* Reads UTF-16 units from byte `at`, where a character starts, until the next character would pass
 * byte `end` or unit `count`: the byte reached, and how many units were read. */
static litryn_result units(const litryn_source *source, size_t at, size_t end, size_t count,
                           size_t *out_at, size_t *out_count)
{
    reading p = {.source = source, .length = litryn_source_length(source)};
    size_t read = 0;
    while (at < end)
    {
        const unsigned char *b = NULL;
        size_t left = 0;
        const litryn_result r = ahead(&p, at, 4, &b, &left);
        if (r != LITRYN_OK)
        {
            return r;
        }
        /* Of ASCII a byte is a unit: as much of it as is held goes at once. */
        const size_t room = end - at < count - read ? end - at : count - read;
        const size_t most = left < room ? left : room;
        size_t plain = 0;
        while (plain < most && b[plain] < 0x80u)
        {
            ++plain;
        }
        if (plain)
        {
            at += plain;
            read += plain;
            continue;
        }
        const size_t scalar = litryn_utf8_scalar_at(b, left);
        const size_t bytes = scalar ? scalar : 1;
        const size_t wide = scalar == 4 ? 2 : 1;
        if (bytes > end - at || wide > count - read)
        {
            break;
        }
        at += bytes;
        read += wide;
    }
    *out_at = at;
    *out_count = read;
    return LITRYN_OK;
}

litryn_result litryn_line_index_place(const litryn_line_index *index, const litryn_source *source,
                                      litryn_line_unit unit, size_t byte, litryn_line_place *out)
{
    const size_t line = litryn_line_index_line(index, byte);
    const size_t start = litryn_line_index_start(index, line);
    *out = (litryn_line_place){.line = line, .character = byte - start};
    size_t at = 0;
    return unit == LITRYN_LINE_UTF8 ? LITRYN_OK
                                    : units(source, start, byte, SIZE_MAX, &at, &out->character);
}

/* Moves byte *at of the line that starts at `start` out of the character it stands inside, to where
 * that begins. */
static litryn_result leave_character(const litryn_source *source, size_t start, size_t *at)
{
    unsigned char b[6]; /* Three on each side: a character is four at most. */
    const size_t from = *at - start < 3 ? start : *at - 3;
    const size_t length = litryn_source_length(source) - from;
    const size_t read = length < sizeof(b) ? length : sizeof(b);
    const litryn_result r =
        litryn_source_copy(source, litryn_source_revision(source), from, read, b);
    for (size_t i = from; r == LITRYN_OK && i < *at; ++i)
    {
        if (litryn_utf8_scalar_at(b + (i - from), read - (i - from)) > *at - i)
        {
            *at = i;
        }
    }
    return r;
}

litryn_result litryn_line_index_byte(const litryn_line_index *index, const litryn_source *source,
                                     litryn_line_unit unit, litryn_line_place place, size_t *out)
{
    const size_t lines = litryn_line_index_count(index);
    if (place.line >= lines)
    {
        *out = index->length;
        return LITRYN_OK;
    }
    const size_t start = litryn_line_index_start(index, place.line);
    size_t end = index->length;
    if (place.line + 1 < lines)
    {
        end = litryn_line_index_start(index, place.line + 1);
        const size_t last = end - start > 1 ? 2 : 1;
        unsigned char b[2] = {0};
        const litryn_result r =
            litryn_source_copy(source, litryn_source_revision(source), end - last, last, b);
        if (r != LITRYN_OK)
        {
            return r;
        }
        end -= last == 2 && b[0] == '\r' && b[1] == '\n' ? 2 : 1;
    }
    size_t read = 0;
    *out = place.character < end - start ? start + place.character : end;
    return unit == LITRYN_LINE_UTF8 ? leave_character(source, start, out)
                                    : units(source, start, end, place.character, out, &read);
}
