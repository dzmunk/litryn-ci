#ifndef LITRYN_JSON_H
#define LITRYN_JSON_H
#include "litryn/vector.h"
#include <stddef.h>

/* JSON text (RFC 8259): the one writer of the editor worker's JSON answers, of a list of commands
 * and of `litryn compile --json`. */

/* Writes at the end of `out`, a vector of bytes which it keeps to `limit` bytes in all. The first
 * failure stands: each call after it writes nothing and returns it too, so a run of calls is
 * checked once. LITRYN_ERROR_LIMIT past the limit. */
typedef struct litryn_json_writer
{
    litryn_vector *out;
    size_t limit;
    litryn_result status;
} litryn_json_writer;

/* `length` bytes as they are. */
litryn_result litryn_json_bytes(litryn_json_writer *, const void *bytes, size_t length);
/* What `format` spells, as it is, however long. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
litryn_result litryn_json_put(litryn_json_writer *, const char *format, ...);
/* A string in its quotes: its quote, backslash and control bytes escaped, and each run of bytes no
 * UTF-8 holds as U+FFFD, since JSON is UTF-8. */
litryn_result litryn_json_string(litryn_json_writer *, const void *bytes, size_t length);
/* The same for a string that ends with a zero byte. */
litryn_result litryn_json_quoted(litryn_json_writer *, const char *text);
/* The bytes without the quotes: part of a string. */
litryn_result litryn_json_part(litryn_json_writer *, const void *bytes, size_t length);
#endif
