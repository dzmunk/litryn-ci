#include "cluster_parts.h"
#include "utf8.h"
#include <string.h>
#include <utf8proc.h>

#define TRY(x) \
    do \
    { \
        litryn_result s_ = (x); \
        if (s_ != LITRYN_OK) \
            return s_; \
    } while (0)

/* What a line's marks tell of a byte. */
enum
{
    BOUNDARY = 1, /* A grapheme starts with it, or the line ends before it. */
    SHOWS = 2     /* A scalar starts with it that a face draws. */
};

static bool shows_scalar(utf8proc_int32_t scalar)
{
    return !utf8proc_get_property(scalar)->ignorable;
}

bool litryn_cluster_end_shows(const unsigned char *text, size_t length)
{
    if (!text || !length)
    {
        return false;
    }
    size_t i = length - 1;
    while (i && length - i < 4 && (text[i] & 0xC0u) == 0x80u)
    {
        --i;
    }
    return litryn_utf8_scalar_at(text + i, length - i) == length - i &&
           shows_scalar((utf8proc_int32_t)litryn_utf8_scalar_of(text + i, length - i));
}

litryn_result litryn_cluster_cuts_init(litryn_cluster_cuts *u, litryn_allocator allocator,
                                       const litryn_evaluated_snapshot *text,
                                       const litryn_forward_targets *targets)
{
    *u = (litryn_cluster_cuts){.text = text, .targets = targets, .line = SIZE_MAX};
    TRY(litryn_vector_init(&u->parts, allocator, sizeof(litryn_cluster_part),
                           _Alignof(litryn_cluster_part)));
    TRY(litryn_vector_init(&u->held, allocator, 1, 1));
    return litryn_vector_init(&u->marks, allocator, 1, 1);
}

void litryn_cluster_cuts_destroy(litryn_cluster_cuts *u)
{
    litryn_vector_destroy(&u->parts);
    litryn_vector_destroy(&u->marks);
    litryn_vector_destroy(&u->held);
}

/* The marks of the box's line, read once for all its clusters. */
static litryn_result line_marks(litryn_cluster_cuts *u, const litryn_cluster_box *c, size_t *visits,
                                size_t limit)
{
    if (u->line == c->line)
    {
        return LITRYN_OK;
    }
    const size_t n = c->line_end - c->line_start;
    if (n >= limit - *visits)
    {
        return LITRYN_ERROR_LIMIT;
    }
    *visits += n + 1;
    u->line = SIZE_MAX;
    u->marks.length = 0;
    TRY(litryn_vector_reserve(&u->marks, n + 1));
    unsigned char *const marks = u->marks.data;
    memset(marks, 0, n + 1);
    const unsigned char *text;
    TRY(litryn_text_sequence_read(u->text->records.chunks, &u->near, c->line_start, n, &u->held,
                                  &text));
    if (!text)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    utf8proc_int32_t previous = 0;
    utf8proc_int32_t state = 0;
    bool have = false;
    litryn_utf8_decoder decoder = {.valid = true};
    size_t first = 0;
    for (size_t i = 0; i < n; ++i)
    {
        first = decoder.have ? first : i;
        if (!litryn_utf8_decode_byte(&decoder, text[i]))
        {
            if (!decoder.valid)
            {
                decoder = (litryn_utf8_decoder){.valid = true};
                have = false;
                state = 0;
                marks[first] = marks[i] = BOUNDARY | SHOWS;
            }
            continue;
        }
        const utf8proc_int32_t scalar = (utf8proc_int32_t)litryn_utf8_decoded_scalar(&decoder);
        const bool starts = !have || utf8proc_grapheme_break_stateful(previous, scalar, &state);
        marks[first] =
            (unsigned char)((starts ? BOUNDARY : 0) | (shows_scalar(scalar) ? SHOWS : 0));
        previous = scalar;
        have = true;
    }
    marks[n] = BOUNDARY;
    u->marks.length = n + 1;
    u->line = c->line;
    return LITRYN_OK;
}

litryn_result litryn_cluster_boundary(litryn_cluster_cuts *u, const litryn_cluster_box *c,
                                      size_t at, size_t *visits, size_t limit, bool *out)
{
    *out = true;
    if (at > c->line_start && at < c->line_end && c->line_end <= u->text->text_length)
    {
        TRY(line_marks(u, c, visits, limit));
        *out = (((const unsigned char *)u->marks.data)[at - c->line_start] & BOUNDARY) != 0;
    }
    return LITRYN_OK;
}

/* Part k of n even parts of [left, right), the first leftmost unless rtl; false where it is too
 * narrow for each to have a width. */
static bool share(litryn_i64 left, litryn_i64 right, size_t k, size_t n, bool rtl,
                  litryn_i64 *part_left, litryn_i64 *part_right)
{
    if (left >= right || (left < 0 && right > INT64_MAX + left) || n > UINT32_MAX ||
        (litryn_u64)(right - left) < n)
    {
        return false;
    }
    const litryn_u64 width = (litryn_u64)(right - left);
    const size_t from = rtl ? n - 1 - k : k;
    /* width / n * i + width % n * i / n, exact and without overflow for i <= n < 2^32. */
    const litryn_u64 q = width / n;
    const litryn_u64 m = width % n;
    *part_left = left + (litryn_i64)(q * from + m * from / n);
    *part_right = left + (litryn_i64)(q * (from + 1) + m * (from + 1) / n);
    return true;
}

/* The parts of the texts' bytes, without their boxes; none where another thing holds some. */
static litryn_result part_bytes(litryn_cluster_cuts *u, const litryn_cluster_box *c, size_t *visits,
                                size_t limit)
{
    const unsigned char *const marks = u->marks.data;
    size_t text_end = c->start;
    litryn_cluster_part part = {.target = SIZE_MAX};
    for (size_t at = c->start; at < c->end; at = part.end)
    {
        if (at == text_end)
        {
            const size_t before = part.target;
            TRY(litryn_forward_text_piece(u->text, u->targets, at, c->end, visits, limit,
                                          &part.target, &text_end));
            if (part.target == SIZE_MAX || (before != SIZE_MAX && part.target <= before))
            {
                u->parts.length = 0;
                return LITRYN_OK;
            }
        }
        part.start = at;
        part.end = at + 1;
        while (part.end < text_end && !(marks[part.end - c->line_start] & BOUNDARY))
        {
            ++part.end;
        }
        part.joined = part.end < c->end && !(marks[part.end - c->line_start] & BOUNDARY);
        TRY(litryn_vector_append(&u->parts, &part, 1));
    }
    return LITRYN_OK;
}

litryn_result litryn_cluster_cut(litryn_cluster_cuts *u, const litryn_cluster_box *c,
                                 size_t *visits, size_t limit, size_t *count)
{
    *count = 1;
    u->parts.length = 0;
    if (c->end <= c->start || c->end - c->start < 2 || c->start < c->line_start ||
        c->end > c->line_end || c->line_end > u->text->text_length)
    {
        return LITRYN_OK;
    }
    const unsigned char *text;
    TRY(litryn_text_sequence_read(u->text->records.chunks, &u->near, c->start, c->end - c->start,
                                  &u->held, &text));
    if (!text || litryn_utf8_scalar_at(text, c->end - c->start) == c->end - c->start)
    {
        return LITRYN_OK;
    }
    TRY(line_marks(u, c, visits, limit));
    TRY(part_bytes(u, c, visits, limit));
    const unsigned char *const marks = u->marks.data;
    litryn_cluster_part *const parts = u->parts.data;
    const size_t n = u->parts.length;
    /* A grapheme's parts are of one kind: they show something, or none does. */
    size_t shown = 0;
    for (size_t k = 0, first = 0; k < n; ++k)
    {
        if (parts[k].joined)
        {
            continue;
        }
        bool shows = false;
        for (size_t at = parts[first].start; at < parts[k].end; ++at)
        {
            shows = shows || (marks[at - c->line_start] & SHOWS);
        }
        for (; first <= k; ++first)
        {
            parts[first].empty = !shows;
        }
        shown += shows;
    }
    bool cut = n > 1 && shown;
    litryn_i64 past = c->rtl ? c->right : c->left; /* Where the last share ended. */
    for (size_t k = 0, share_of = 0; cut && k < n;)
    {
        size_t of = 1;
        while (parts[k + of - 1].joined)
        {
            ++of;
        }
        litryn_i64 left = past;
        litryn_i64 right = past;
        if (!parts[k].empty)
        {
            cut = share(c->left, c->right, share_of++, shown, c->rtl, &left, &right);
            past = c->rtl ? left : right;
        }
        for (size_t i = 0; cut && i < of; ++i)
        {
            parts[k + i].left = left;
            parts[k + i].right = right;
            cut = parts[k].empty ||
                  share(left, right, i, of, c->rtl, &parts[k + i].left, &parts[k + i].right);
        }
        k += of;
    }
    u->parts.length = cut ? n : 0;
    *count = cut ? n : 1;
    return LITRYN_OK;
}
