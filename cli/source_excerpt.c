#include "source_excerpt.h"
#include "utf8.h"
#include "utf8proc.h"
#include <stdbool.h>

static const char replacement[] = "\xEF\xBF\xBD"; /* U+FFFD */
static const char ellipsis[] = "\xE2\x80\xA6";    /* U+2026, where a long line is cut */

/* Of a long line, the bytes shown before the problem's start and from it: a line of a megabyte
 * shows the part that matters. */
#define REACH ((size_t)120)

/* One character of the line from bytes[at]: its byte length, its display width, and whether it
 * shows as U+FFFD. */
typedef struct unit
{
    size_t bytes, width;
    bool replaced;
} unit;

static unit unit_at(const unsigned char *bytes, size_t at, size_t end)
{
    litryn_utf8_decoder decoder = {.valid = true};
    size_t n = 0;
    while (at + n < end)
    {
        const bool complete = litryn_utf8_decode_byte(&decoder, bytes[at + n]);
        ++n;
        if (!decoder.valid)
        {
            break;
        }
        if (complete)
        {
            const litryn_u32 scalar = litryn_utf8_decoded_scalar(&decoder);
            if (scalar < 0x20 || (scalar >= 0x7F && scalar < 0xA0))
            {
                return (unit){.bytes = n, .width = 1, .replaced = true};
            }
            const int width = utf8proc_charwidth((utf8proc_int32_t)scalar);
            return (unit){.bytes = n, .width = width > 0 ? (size_t)width : 0};
        }
    }
    /* A byte that begins no scalar, or a sequence cut short: that byte alone. */
    return (unit){.bytes = 1, .width = 1, .replaced = true};
}

static size_t digits(size_t n)
{
    size_t d = 1;
    while (n >= 10)
    {
        n /= 10;
        ++d;
    }
    return d;
}

void litryn_source_excerpt(FILE *out, const unsigned char *bytes, size_t length, size_t line,
                           size_t start, size_t end)
{
    if (!bytes || start > length)
    {
        return;
    }
    size_t first = start;
    while (first > 0 && bytes[first - 1] != '\n' && bytes[first - 1] != '\r')
    {
        --first;
    }
    size_t last = start;
    while (last < length && bytes[last] != '\n' && bytes[last] != '\r')
    {
        ++last;
    }
    /* A long line is cut, at a character's start, REACH bytes either side of the start. */
    const bool before = start - first > REACH;
    const bool after = last - start > 2 * REACH;
    if (before)
    {
        first = start - REACH;
        while (first < start && (bytes[first] & 0xC0) == 0x80)
        {
            ++first;
        }
    }
    if (after)
    {
        const size_t line_end = last;
        last = start + 2 * REACH;
        while (last < line_end && (bytes[last] & 0xC0) == 0x80)
        {
            ++last;
        }
    }
    end = end < start ? start : end > last ? last : end;
    const int gutter = (int)(digits(line) < 4 ? 4 : digits(line));
    fprintf(out, " %*zu | %s", gutter, line, before ? ellipsis : "");
    for (size_t at = first; at < last;)
    {
        const unit u =
            bytes[at] == '\t' ? (unit){.bytes = 1, .width = 0} : unit_at(bytes, at, last);
        if (u.replaced)
        {
            fputs(replacement, out);
        }
        else
        {
            fwrite(bytes + at, 1, u.bytes, out);
        }
        at += u.bytes;
    }
    fprintf(out, "%s\n %*s | %s", after ? ellipsis : "", gutter, "", before ? " " : "");
    size_t at = first;
    for (; at < start;)
    {
        if (bytes[at] == '\t')
        {
            fputc('\t', out);
            ++at;
            continue;
        }
        const unit u = unit_at(bytes, at, last);
        for (size_t k = 0; k < u.width; ++k)
        {
            fputc(' ', out);
        }
        at += u.bytes;
    }
    fputc('^', out);
    bool marked = false;
    for (; at < end;)
    {
        const unit u =
            bytes[at] == '\t' ? (unit){.bytes = 1, .width = 1} : unit_at(bytes, at, last);
        /* The caret stands for the first column of the first character. */
        for (size_t k = marked ? 0 : 1; k < u.width; ++k)
        {
            fputc('~', out);
        }
        marked = marked || u.width != 0;
        at += u.bytes;
    }
    fputc('\n', out);
}
