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
