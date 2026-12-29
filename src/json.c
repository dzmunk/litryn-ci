#include "json.h"
#include "utf8.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const unsigned char replacement[] = {0xef, 0xbf, 0xbd}; /* U+FFFD */

litryn_result litryn_json_bytes(litryn_json_writer *w, const void *bytes, size_t length)
{
    if (w->status == LITRYN_OK && length)
    {
        w->status = w->out->length > w->limit || length > w->limit - w->out->length
                        ? LITRYN_ERROR_LIMIT
                        : litryn_vector_append(w->out, bytes, length);
    }
    return w->status;
}

litryn_result litryn_json_put(litryn_json_writer *w, const char *format, ...)
{
    if (w->status != LITRYN_OK)
    {
        return w->status;
    }
    va_list arguments;
    va_start(arguments, format);
    va_list again;
    va_copy(again, arguments);
    char small[256];
    const int n = vsnprintf(small, sizeof(small), format, arguments);
    va_end(arguments);
    const size_t length = n < 0 ? 0 : (size_t)n;
    if (n < 0)
    {
        w->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else if (length < sizeof(small))
    {
        litryn_json_bytes(w, small, length);
    }
    else if (w->out->length > w->limit || length > w->limit - w->out->length)
    {
        w->status = LITRYN_ERROR_LIMIT;
    }
    else
    {
        /* Spelled where it stays, the zero byte after it in room the vector keeps. */
        const size_t start = w->out->length;
        w->status = length > SIZE_MAX - 1 - start
                        ? LITRYN_ERROR_OVERFLOW
                        : litryn_vector_reserve(w->out, start + length + 1);
        if (w->status == LITRYN_OK)
        {
            (void)vsnprintf((char *)w->out->data + start, length + 1, format, again);
            w->out->length = start + length;
        }
    }
    va_end(again);
    return w->status;
}

litryn_result litryn_json_part(litryn_json_writer *w, const void *bytes, size_t length)
{
    const unsigned char *b = bytes;
    size_t run = 0; /* Where the bytes written as they are begin. */
    for (size_t i = 0; i < length && w->status == LITRYN_OK;)
    {
        if (b[i] >= 0x20 && b[i] < 0x80 && b[i] != '"' && b[i] != '\\')
        {
            ++i;
            continue;
        }
        const size_t whole = b[i] < 0x80 ? 0 : litryn_utf8_scalar_at(b + i, length - i);
        if (whole)
        {
            i += whole;
            continue;
        }
        litryn_json_bytes(w, b + run, i - run);
        if (b[i] >= 0x80)
        {
            litryn_json_bytes(w, replacement, sizeof(replacement));
            i += litryn_utf8_malformed_at(b + i, length - i);
        }
        else
        {
            litryn_json_put(w, b[i] < 0x20 ? "\\u%04x" : "\\%c", (unsigned)b[i]);
            ++i;
        }
        run = i;
    }
    return length ? litryn_json_bytes(w, b + run, length - run) : w->status;
}

litryn_result litryn_json_string(litryn_json_writer *w, const void *bytes, size_t length)
{
    litryn_json_bytes(w, "\"", 1);
    litryn_json_part(w, bytes, length);
    return litryn_json_bytes(w, "\"", 1);
}

litryn_result litryn_json_quoted(litryn_json_writer *w, const char *text)
{
    return litryn_json_string(w, text, strlen(text));
}

litryn_result litryn_json_without(litryn_json_writer *w, const char *text, const char *left_out)
{
    litryn_json_bytes(w, "\"", 1);
    for (size_t n = strcspn(text, left_out);; n = strcspn(text, left_out))
    {
        litryn_json_part(w, text, n);
        if (!text[n])
        {
            return litryn_json_bytes(w, "\"", 1);
        }
        text += n + 1;
    }
}

/* A text being read: its bytes, and where the reading stands. */
typedef struct reader
{
    const unsigned char *b;
    size_t length, at;
} reader;

static void space(reader *r)
{
    while (r->at < r->length && (r->b[r->at] == ' ' || r->b[r->at] == '\t' || r->b[r->at] == '\n' ||
                                 r->b[r->at] == '\r'))
    {
        ++r->at;
    }
}

static bool at(const reader *r, unsigned char c)
{
    return r->at < r->length && r->b[r->at] == c;
}

static bool digit(const reader *r)
{
    return r->at < r->length && r->b[r->at] >= '0' && r->b[r->at] <= '9';
}

static bool digits(reader *r)
{
    const size_t from = r->at;
    while (digit(r))
    {
        ++r->at;
    }
    return r->at > from;
}

static bool number(reader *r)
{
    r->at += at(r, '-');
    if (at(r, '0'))
    {
        ++r->at;
    }
    else if (!digits(r))
    {
        return false;
    }
    if (at(r, '.'))
    {
        ++r->at;
        if (!digits(r))
        {
            return false;
        }
    }
    if (at(r, 'e') || at(r, 'E'))
    {
        ++r->at;
        r->at += at(r, '+') || at(r, '-');
        return digits(r);
    }
    return true;
}

/* A hexadecimal digit's value, 16 for any other byte. */
static unsigned hexadecimal(unsigned char c)
{
    return c >= '0' && c <= '9'   ? (unsigned)(c - '0')
           : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a') + 10u
           : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A') + 10u
                                  : 16u;
}

/* From the opening quote to past the closing one. */
static bool string(reader *r, bool *escaped)
{
    for (++r->at; r->at < r->length && r->b[r->at] != '"'; ++r->at)
    {
        if (r->b[r->at] < 0x20)
        {
            return false;
        }
        if (r->b[r->at] != '\\')
        {
            continue;
        }
        *escaped = true;
        ++r->at;
        if (at(r, 'u'))
        {
            for (size_t k = 0; k < 4; ++k)
            {
                ++r->at;
                if (r->at >= r->length || hexadecimal(r->b[r->at]) > 15)
                {
                    return false;
                }
            }
        }
        else if (r->at >= r->length || !r->b[r->at] || !strchr("\"\\/bfnrt", r->b[r->at]))
        {
            return false;
        }
    }
    return r->at++ < r->length;
}

static bool word(reader *r, const char *spelled)
{
    const size_t n = strlen(spelled);
    if (n > r->length - r->at || memcmp(r->b + r->at, spelled, n) != 0)
    {
        return false;
    }
    r->at += n;
    return true;
}

/* A value that holds none, or the opening bracket of one that may. */
static bool scalar(reader *r, litryn_json_value *v)
{
    if (r->at >= r->length)
    {
        return false;
    }
    switch (r->b[r->at])
    {
        case '{':
        case '[':
            v->kind = r->b[r->at++] == '{' ? LITRYN_JSON_OBJECT : LITRYN_JSON_ARRAY;
            return true;
        case '"':
            v->kind = LITRYN_JSON_STRING;
            return string(r, &v->escaped);
        case 'n':
            v->kind = LITRYN_JSON_NULL;
            return word(r, "null");
        case 't':
            v->kind = LITRYN_JSON_TRUE;
            return word(r, "true");
        case 'f':
            v->kind = LITRYN_JSON_FALSE;
            return word(r, "false");
        default:
            v->kind = LITRYN_JSON_NUMBER;
            return number(r);
    }
}

/* The reading of `values`, whose open arrays and objects each name in `after`, until they close,
 * the one that holds them (NONE for the outermost). */
static litryn_result read_values(reader *r, litryn_vector *values)
{
    const litryn_result malformed = LITRYN_ERROR_INVALID_ARGUMENT;
    size_t open = LITRYN_JSON_NONE;
    for (;;)
    {
        /* One value, after its name in an object. */
        const bool named =
            open != LITRYN_JSON_NONE &&
            ((const litryn_json_value *)values->data)[open].kind == LITRYN_JSON_OBJECT;
        litryn_json_value v = {0};
        for (int part = named ? 0 : 1; part < 2; ++part)
        {
            v = (litryn_json_value){.after = values->length + 1};
            space(r);
            v.start = r->at;
            if (!scalar(r, &v) || (part == 0 && v.kind != LITRYN_JSON_STRING))
            {
                return malformed;
            }
            v.length = r->at - v.start;
            const litryn_result kept = litryn_vector_push(values, &v, sizeof(v));
            if (kept != LITRYN_OK)
            {
                return kept;
            }
            space(r);
            if (part == 0 && !at(r, ':'))
            {
                return malformed;
            }
            r->at += part == 0;
        }
        litryn_json_value *all = values->data;
        if (open != LITRYN_JSON_NONE)
        {
            ++all[open].count;
        }
        if (v.kind == LITRYN_JSON_ARRAY || v.kind == LITRYN_JSON_OBJECT)
        {
            const size_t held = values->length - 1;
            all[held].after = open;
            open = held;
            if (!at(r, v.kind == LITRYN_JSON_OBJECT ? '}' : ']'))
            {
                continue;
            }
        }
        /* What it ends, and all that ends there with it. */
        while (open != LITRYN_JSON_NONE && at(r, all[open].kind == LITRYN_JSON_OBJECT ? '}' : ']'))
        {
            const size_t holder = all[open].after;
            ++r->at;
            all[open].length = r->at - all[open].start;
            all[open].after = values->length;
            open = holder;
            space(r);
        }
        if (open == LITRYN_JSON_NONE)
        {
            return r->at == r->length ? LITRYN_OK : malformed;
        }
        if (!at(r, ','))
        {
            return malformed;
        }
        ++r->at;
    }
}

litryn_result litryn_json_read(litryn_allocator allocator, const void *bytes, size_t length,
                               litryn_json *out)
{
    litryn_json j = {.bytes = bytes};
    litryn_result r = litryn_vector_init(&j.values, allocator, sizeof(litryn_json_value),
                                         _Alignof(litryn_json_value));
    if (r != LITRYN_OK)
    {
        return r;
    }
    reader read = {.b = bytes, .length = length};
    r = read_values(&read, &j.values);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&j.values);
        return r;
    }
    *out = j;
    return LITRYN_OK;
}

void litryn_json_destroy(litryn_json *j)
{
    litryn_vector_destroy(&j->values);
    *j = (litryn_json){0};
}

static const litryn_json_value *value_at(const litryn_json *j, size_t value)
{
    return value < j->values.length ? (const litryn_json_value *)j->values.data + value : NULL;
}

litryn_json_kind litryn_json_kind_of(const litryn_json *j, size_t value)
{
    const litryn_json_value *v = value_at(j, value);
    return v ? v->kind : LITRYN_JSON_NULL;
}

size_t litryn_json_member(const litryn_json *j, size_t object, const char *name)
{
    const litryn_json_value *v = value_at(j, object);
    if (!v || v->kind != LITRYN_JSON_OBJECT)
    {
        return LITRYN_JSON_NONE;
    }
    size_t key = v->count ? object + 1 : LITRYN_JSON_NONE;
    while (key != LITRYN_JSON_NONE && !litryn_json_is(j, key, name))
    {
        key = litryn_json_next(j, object, key + 1);
    }
    return key == LITRYN_JSON_NONE ? key : key + 1;
}

size_t litryn_json_first(const litryn_json *j, size_t array)
{
    const litryn_json_value *v = value_at(j, array);
    return v && v->kind == LITRYN_JSON_ARRAY && v->count ? array + 1 : LITRYN_JSON_NONE;
}

size_t litryn_json_next(const litryn_json *j, size_t array, size_t value)
{
    const litryn_json_value *v = value_at(j, array);
    const litryn_json_value *from = value_at(j, value);
    return v && from && from->after < v->after ? from->after : LITRYN_JSON_NONE;
}

/* The four hexadecimal digits at `b`, already read once. */
static litryn_u32 unit_at(const unsigned char *b)
{
    litryn_u32 unit = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        unit = unit * 16u + hexadecimal(b[k]);
    }
    return unit;
}

/* What the escape at `b`, `left` bytes before the string's end, reads as in UTF-8: its bytes, and
 * in `*written` how many bytes write it. */
static size_t unescaped(const unsigned char *b, size_t left, unsigned char out[4], size_t *written)
{
    static const char names[] = "bfnrt";
    static const char meant[] = "\b\f\n\r\t";
    *written = 2;
    if (b[1] != 'u')
    {
        const char *named = strchr(names, b[1]);
        out[0] = named ? (unsigned char)meant[named - names] : b[1];
        return 1;
    }
    *written = 6;
    litryn_u32 scalar = unit_at(b + 2);
    if (scalar >= 0xd800u && scalar < 0xe000u)
    {
        const litryn_u32 low =
            scalar < 0xdc00u && left >= 12 && b[6] == '\\' && b[7] == 'u' ? unit_at(b + 8) : 0;
        const bool paired = low >= 0xdc00u && low < 0xe000u;
        *written = paired ? 12 : 6;
        scalar = paired ? 0x10000u + ((scalar - 0xd800u) << 10) + (low - 0xdc00u) : 0xfffdu;
    }
    return litryn_utf8_encode_scalar(scalar, out);
}

bool litryn_json_is(const litryn_json *j, size_t value, const char *text)
{
    const litryn_json_value *v = value_at(j, value);
    if (!v || v->kind != LITRYN_JSON_STRING)
    {
        return false;
    }
    const unsigned char *b = j->bytes + v->start + 1;
    const size_t length = v->length - 2;
    const size_t sought = strlen(text);
    if (!v->escaped)
    {
        return length == sought && memcmp(b, text, length) == 0;
    }
    size_t met = 0;
    for (size_t i = 0; i < length;)
    {
        unsigned char read[4] = {b[i]};
        size_t written = 1;
        const size_t n = b[i] == '\\' ? unescaped(b + i, length - i, read, &written) : 1;
        if (n > sought - met || memcmp(text + met, read, n) != 0)
        {
            return false;
        }
        met += n;
        i += written;
    }
    return met == sought;
}

litryn_result litryn_json_text(const litryn_json *j, size_t value, litryn_vector *out)
{
    const litryn_json_value *v = value_at(j, value);
    if (!v || v->kind != LITRYN_JSON_STRING)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const unsigned char *b = j->bytes + v->start + 1;
    const size_t length = v->length - 2;
    const size_t before = out->length;
    /* Its escapes make it no longer: room for all of it at once. */
    litryn_result r = length > SIZE_MAX - before ? LITRYN_ERROR_OVERFLOW
                                                 : litryn_vector_reserve(out, before + length);
    for (size_t i = 0; r == LITRYN_OK && i < length;)
    {
        const unsigned char *escape = v->escaped ? memchr(b + i, '\\', length - i) : NULL;
        const size_t plain = escape ? (size_t)(escape - (b + i)) : length - i;
        r = plain ? litryn_vector_append(out, b + i, plain) : LITRYN_OK;
        i += plain;
        if (r == LITRYN_OK && escape)
        {
            unsigned char read[4];
            size_t written = 0;
            const size_t n = unescaped(b + i, length - i, read, &written);
            r = litryn_vector_append(out, read, n);
            i += written;
        }
    }
    return r;
}

const char *litryn_json_written(const litryn_json *j, size_t value, size_t *length)
{
    const litryn_json_value *v = value_at(j, value);
    *length = v ? v->length : 0;
    return v ? (const char *)j->bytes + v->start : NULL;
}

bool litryn_json_whole(const litryn_json *j, size_t value, size_t *out)
{
    const litryn_json_value *v = value_at(j, value);
    if (!v || v->kind != LITRYN_JSON_NUMBER)
    {
        return false;
    }
    size_t n = 0;
    for (size_t i = 0; i < v->length; ++i)
    {
        const unsigned char c = j->bytes[v->start + i];
        if (c < '0' || c > '9' || n > (SIZE_MAX - (size_t)(c - '0')) / 10)
        {
            return false;
        }
        n = n * 10 + (size_t)(c - '0');
    }
    *out = n;
    return true;
}
