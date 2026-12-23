/* The form of the source the editor writes (source_form.h). */
#include "source_form.h"
#include "parser_cursor.h"
#include "publishing.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define TRY(expression) \
    do \
    { \
        const litryn_result try_result = (expression); \
        if (try_result != LITRYN_OK) \
        { \
            return try_result; \
        } \
    } while (0)

const char *litryn_form_line_ending(const litryn_source *source, litryn_u64 revision)
{
    litryn_parser_cursor cursor;
    if (litryn_parser_cursor_init(source, revision, &cursor) != LITRYN_OK)
    {
        return "\n";
    }
    while (cursor.position < cursor.length)
    {
        const int byte = litryn_parser_peek(&cursor, 0);
        if (byte == '\r')
        {
            return litryn_parser_peek(&cursor, 1) == '\n' ? "\r\n" : "\r";
        }
        if (byte == '\n')
        {
            return "\n";
        }
        litryn_parser_advance(&cursor, 1);
    }
    return "\n";
}

litryn_result litryn_form_indent_width(const litryn_source *source, litryn_u64 revision, size_t at,
                                       size_t *width, bool *blank)
{
    size_t used = 0;
    char byte = 0;
    while (used < at)
    {
        TRY(litryn_source_copy(source, revision, at - used - 1, 1, &byte));
        if (byte != ' ' && byte != '\t')
        {
            break;
        }
        ++used;
    }
    *blank = used == at || byte == '\n' || byte == '\r';
    *width = used;
    return LITRYN_OK;
}

/* The `width` bytes from `at` as an indent (litryn_form_indent). */
static litryn_result indent_from(const litryn_source *source, litryn_u64 revision,
                                 litryn_allocator a, size_t at, size_t width, char **indent)
{
    if (width > SIZE_MAX - 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *text = NULL;
    TRY(litryn_allocate(a, width + 3, 1, (void **)&text));
    const litryn_result r =
        width ? litryn_source_copy(source, revision, at, width, text) : LITRYN_OK;
    if (r != LITRYN_OK)
    {
        litryn_deallocate(a, text, width + 3, 1);
        return r;
    }
    memcpy(text + width, "  ", 3);
    *indent = text;
    return LITRYN_OK;
}

litryn_result litryn_form_indent(const litryn_source *source, litryn_u64 revision,
                                 litryn_allocator a, size_t at, char **indent, size_t *width,
                                 bool *blank)
{
    *indent = NULL;
    TRY(litryn_form_indent_width(source, revision, at, width, blank));
    return indent_from(source, revision, a, at - *width, *width, indent);
}

litryn_result litryn_form_line_indent(const litryn_source *source, litryn_u64 revision,
                                      litryn_allocator a, size_t at, char **indent, size_t *width,
                                      bool *blank)
{
    *indent = NULL;
    size_t start = at;
    size_t text = at; /* The first byte of the line that is no space, or `at`. */
    char byte = 0;
    while (start)
    {
        TRY(litryn_source_copy(source, revision, start - 1, 1, &byte));
        if (byte == '\n' || byte == '\r')
        {
            break;
        }
        --start;
        text = byte != ' ' && byte != '\t' ? start : text;
    }
    *blank = text == at;
    *width = text - start;
    return indent_from(source, revision, a, start, *width, indent);
}

void litryn_form_indent_release(litryn_allocator a, char *indent, size_t width)
{
    if (indent)
    {
        litryn_deallocate(a, indent, width + 3, 1);
    }
}

litryn_result litryn_form_put(litryn_vector *out, const char *bytes, size_t length)
{
    return length ? litryn_vector_append(out, bytes, length) : LITRYN_OK;
}

/* Append a fresh declaration, its continuation lines indented by `width` bytes of `indent`. */
static litryn_result indented_record(litryn_vector *out, const char *record, size_t length,
                                     const char *eol, const char *indent, size_t width)
{
    const size_t newline = strlen(eol);
    size_t from = 0;
    for (size_t i = 0; i < length; ++i)
    {
        if (i + newline <= length && !memcmp(record + i, eol, newline))
        {
            TRY(litryn_form_put(out, record + from, i + newline - from));
            TRY(litryn_form_put(out, indent, width));
            i += newline - 1;
            from = i + 1;
        }
    }
    return litryn_form_put(out, record + from, length - from);
}

litryn_result litryn_form_body_insertion(const litryn_source *source, litryn_u64 revision,
                                         litryn_allocator a, litryn_authored_origin declaration,
                                         litryn_authored_origin body, const char *record,
                                         size_t length, bool fresh, litryn_vector *out,
                                         size_t *start)
{
    const char *eol = litryn_form_line_ending(source, revision);
    const size_t newline = strlen(eol);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    /* The child's indentation is the indent and two spaces; the parent's, its first `width`. */
    if (!body.length)
    {
        TRY(litryn_form_indent(source, revision, a, declaration.start, &indent, &width, &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = declaration.start + declaration.length;
        litryn_result r = litryn_form_put(out, "{", 1);
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, indent, blank ? width : 0) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, "}", 1) : r;
        litryn_form_indent_release(a, indent, width);
        return r;
    }
    const size_t close = body.start + body.length - 1;
    TRY(litryn_form_indent(source, revision, a, close, &indent, &width, &blank));
    litryn_result r = LITRYN_OK;
    if (blank)
    {
        const size_t child_width = width + 2;
        *start = close - width;
        r = litryn_form_put(out, indent, child_width);
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, indent, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
    }
    else if (body.length == 2)
    {
        litryn_form_indent_release(a, indent, width);
        TRY(litryn_form_indent(source, revision, a, declaration.start, &indent, &width, &blank));
        const char *const child = blank ? indent : indent + width;
        const size_t child_width = strlen(child);
        *start = close;
        r = litryn_form_put(out, eol, newline);
        r = r == LITRYN_OK ? litryn_form_put(out, child, child_width) : r;
        r = r == LITRYN_OK
                ? indented_record(out, record, length, eol, child, fresh ? child_width : 0)
                : r;
        r = r == LITRYN_OK ? litryn_form_put(out, eol, newline) : r;
        r = r == LITRYN_OK ? litryn_form_put(out, indent, blank ? width : 0) : r;
    }
    else
    {
        *start = close;
        r = indented_record(out, record, length, eol, "", 0);
    }
    litryn_form_indent_release(a, indent, width);
    return r;
}

litryn_result litryn_form_vacant_line(const litryn_source *source, litryn_u64 revision, size_t from,
                                      size_t to, size_t *out, bool *lines)
{
    *out = to;
    *lines = false;
    for (size_t at = from; at < to; ++at)
    {
        char byte;
        TRY(litryn_source_copy(source, revision, at, 1, &byte));
        if (byte != '\n' && byte != '\r')
        {
            continue;
        }
        if (*lines)
        {
            *out = at; /* The end of a line holding nothing. */
            return LITRYN_OK;
        }
        *lines = true;
        if (byte == '\r' && at + 1 < to)
        {
            TRY(litryn_source_copy(source, revision, at + 1, 1, &byte));
            at += byte == '\n';
        }
        *out = at + 1;
    }
    return LITRYN_OK;
}

litryn_result litryn_form_line(const litryn_source *source, litryn_u64 revision, litryn_allocator a,
                               size_t at, bool deeper, const char *record, size_t length,
                               litryn_vector *out, size_t *lead)
{
    const char *const eol = litryn_form_line_ending(source, revision);
    const size_t newline = strlen(eol);
    const size_t end = litryn_source_length(source);
    char *indent = NULL;
    size_t width = 0;
    bool blank = false;
    TRY(litryn_form_line_indent(source, revision, a, at, &indent, &width, &blank));
    const size_t child = deeper && !blank ? width + 2 : width;
    /* What the line goes on with, past the spaces there. */
    char next = '\n';
    litryn_result r = LITRYN_OK;
    for (size_t k = at; r == LITRYN_OK && k < end; ++k)
    {
        r = litryn_source_copy(source, revision, k, 1, &next);
        if (next != ' ' && next != '\t')
        {
            break;
        }
        next = '\n';
    }
    const bool on = next != '\n' && next != '\r';
    r = r == LITRYN_OK && !blank ? litryn_form_put(out, eol, newline) : r;
    r = r == LITRYN_OK && !blank ? litryn_form_put(out, indent, child) : r;
    *lead = out->length;
    r = r == LITRYN_OK ? litryn_form_put(out, record, length) : r;
    r = r == LITRYN_OK && on ? litryn_form_put(out, eol, newline) : r;
    r = r == LITRYN_OK && on ? litryn_form_put(out, indent, next == '}' ? blank ? 0 : width : child)
                             : r;
    litryn_form_indent_release(a, indent, width);
    return r;
}

bool litryn_form_compact(const litryn_source *source, litryn_u64 revision,
                         litryn_authored_origin list, bool compact)
{
    unsigned char chunk[256];
    bool quoted = false;
    bool escaped = false;
    for (size_t at = list.start; list.length && at + 1 < list.start + list.length;)
    {
        const size_t left = list.start + list.length - at;
        const size_t take = left < sizeof(chunk) ? left : sizeof(chunk);
        if (litryn_source_copy(source, revision, at, take, chunk) != LITRYN_OK)
        {
            break;
        }
        for (size_t i = 0; i + 1 < take; ++i)
        {
            /* A separator ending its line says nothing of the spacing within one. */
            if (!quoted && (chunk[i] == ':' || chunk[i] == ',') && chunk[i + 1] != '\n' &&
                chunk[i + 1] != '\r')
            {
                return chunk[i + 1] != ' ' && chunk[i + 1] != '\t';
            }
            quoted ^= chunk[i] == '"' && !escaped;
            escaped = quoted && chunk[i] == '\\' && !escaped;
        }
        at += take - 1;
    }
    return compact;
}

litryn_form_place litryn_form_option(const litryn_source *source, litryn_u64 revision,
                                     litryn_authored_origin list, size_t at, bool compact)
{
    litryn_form_place place = {.start = list.length ? at : list.start,
                               .before = list.length ? "" : "("};
    const size_t end = list.start + list.length;
    size_t next = place.start;
    size_t line = SIZE_MAX; /* The last line ending before the option there. */
    char byte = ')';
    while (next < end)
    {
        if (litryn_source_copy(source, revision, next, 1, &byte) != LITRYN_OK)
        {
            byte = ')';
            break;
        }
        if (byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r')
        {
            break;
        }
        line = byte == '\n' || byte == '\r' ? next : line;
        ++next;
    }
    if (byte == ')')
    {
        memcpy(place.after, list.length ? "" : ")", list.length ? 1 : 2);
        return place;
    }
    place.start = next;
    snprintf(place.after, sizeof(place.after), "%s", litryn_form_comma(compact));
    if (line == SIZE_MAX)
    {
        return place;
    }
    if (line > list.start && litryn_source_copy(source, revision, line, 1, &byte) == LITRYN_OK &&
        byte == '\n' && litryn_source_copy(source, revision, line - 1, 1, &byte) == LITRYN_OK &&
        byte == '\r')
    {
        --line;
    }
    if (next - line < sizeof(place.after) - 1 &&
        litryn_source_copy(source, revision, line, next - line, place.after + 1) == LITRYN_OK)
    {
        place.after[0] = ',';
        place.after[1 + next - line] = 0;
    }
    return place;
}

/* The end of the literal group opening at `at`, `[[…]]` or `[=[…]=]`; `at` where none does. */
static size_t literal_end(const char *text, size_t length, size_t at)
{
    size_t open = at + 1;
    while (open < length && text[open] == '=')
    {
        ++open;
    }
    if (open >= length || text[open] != '[')
    {
        return at;
    }
    const size_t marks = open - at;
    for (size_t i = open + 1; i + marks < length; ++i)
    {
        if (text[i] == ']' && text[i + marks] == ']' &&
            !memcmp(text + i + 1, text + at + 1, marks - 1))
        {
            return i + marks + 1;
        }
    }
    return length;
}

size_t litryn_form_tight(char *options, size_t length)
{
    size_t kept = 0;
    size_t braces = 0;
    size_t literal = 0; /* The end of the last literal group. */
    bool quoted = false;
    bool escaped = false;
    for (size_t i = 0; i < length; ++i)
    {
        const char c = options[i];
        if (!quoted && !braces && i >= literal)
        {
            const char last = kept ? options[kept - 1] : 0;
            if (c == ' ' && (last == '(' || last == ',' || last == ':'))
            {
                continue;
            }
            literal = c == '[' ? literal_end(options, length, i) : literal;
        }
        options[kept++] = c;
        if (i < literal || escaped)
        {
            escaped = false;
        }
        else if (c == '\\' && (quoted || braces))
        {
            escaped = true;
        }
        else if (c == '"' && !braces)
        {
            quoted = !quoted;
        }
        else if (!quoted && (c == '{' || (braces && c == '}')))
        {
            braces = c == '{' ? braces + 1 : braces - 1;
        }
    }
    return kept;
}

/* Units per inch as a ratio, by LITRYN_PUBLISHING_UNIT_*: in 1, mm 127/5, cm 127/50, pt 72, pc 6.
 */
static const unsigned long long per[][2] = {{1, 1}, {1, 1}, {127, 5}, {127, 50}, {72, 1}, {6, 1}};

static unsigned long long gcd_ull(unsigned long long a, unsigned long long b)
{
    while (b)
    {
        const unsigned long long t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int litryn_form_decimal(char *out, size_t size, const char *prefix, const char *sign,
                        unsigned long long n, unsigned long long d, unsigned unit, unsigned places)
{
    static const char *const names[] = {"in", "in", "mm", "cm", "pt", "pc"};
    if (!d || unit >= sizeof(names) / sizeof(names[0]))
    {
        return -2;
    }
    unsigned long long a = per[unit][0];
    unsigned long long b = per[unit][1];
    unsigned long long g = gcd_ull(n, b);
    n /= g ? g : 1;
    b /= g ? g : 1;
    g = gcd_ull(a, d);
    a /= g;
    d /= g;
    if ((a && n > ULLONG_MAX / a) || d > ULLONG_MAX / b)
    {
        return -2;
    }
    n *= a;
    d *= b;
    g = gcd_ull(n, d);
    if (g > 1)
    {
        n /= g;
        d /= g;
    }
    if (!d)
    {
        return -2;
    }
    /* d terminates in base ten within `places` digits exactly when scale is a multiple of it. */
    unsigned long long scale = 1;
    unsigned digits = 0;
    while (scale % d && digits < places && scale <= ULLONG_MAX / 10)
    {
        scale *= 10;
        ++digits;
    }
    if (scale % d || n % d > ULLONG_MAX / (scale / d))
    {
        return -2;
    }
    if (!digits)
    {
        return snprintf(out, size, "%s%s%llu%s", prefix, sign, n / d, names[unit]);
    }
    return snprintf(out, size, "%s%s%llu.%0*llu%s", prefix, sign, n / d, (int)digits,
                    n % d * (scale / d), names[unit]);
}

int litryn_form_length_in(char *out, size_t size, const char *prefix, bool negative,
                          unsigned long long numerator, unsigned long long denominator,
                          unsigned unit)
{
    static const unsigned derived[][2] = {{LITRYN_PUBLISHING_UNIT_PT, 4},
                                          {LITRYN_PUBLISHING_UNIT_MM, 3},
                                          {LITRYN_PUBLISHING_UNIT_IN, 9}};
    const char *sign = negative ? "-" : "";
    int n = unit != LITRYN_PUBLISHING_UNIT_DERIVED
                ? litryn_form_decimal(out, size, prefix, sign, numerator, denominator, unit, 6)
                : -2;
    for (size_t i = 0; n == -2 && i < sizeof(derived) / sizeof(derived[0]); ++i)
    {
        n = litryn_form_decimal(out, size, prefix, sign, numerator, denominator, derived[i][0],
                                derived[i][1]);
    }
    return n != -2 ? n
                   : snprintf(out, size, "%s%s%lluin / %llu", prefix, sign, numerator, denominator);
}

int litryn_form_length(char *out, size_t size, const char *prefix, bool negative,
                       unsigned long long numerator, unsigned long long denominator)
{
    return litryn_form_length_in(out, size, prefix, negative, numerator, denominator,
                                 LITRYN_PUBLISHING_UNIT_DERIVED);
}
