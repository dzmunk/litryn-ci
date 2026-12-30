#ifndef LITRYN_JSON_H
#define LITRYN_JSON_H
#include "litryn/vector.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* JSON text (RFC 8259), written and read: the answers of the editor's worker and of the language
 * server, and the messages the server is sent. */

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
/* The same without the bytes `left_out` names. */
litryn_result litryn_json_without(litryn_json_writer *, const char *text, const char *left_out);
/* The bytes without the quotes: part of a string. */
litryn_result litryn_json_part(litryn_json_writer *, const void *bytes, size_t length);

typedef enum litryn_json_kind
{
    LITRYN_JSON_NULL,
    LITRYN_JSON_FALSE,
    LITRYN_JSON_TRUE,
    LITRYN_JSON_NUMBER,
    LITRYN_JSON_STRING,
    LITRYN_JSON_ARRAY,
    LITRYN_JSON_OBJECT
} litryn_json_kind;

/* A value of a text read, known by its place in it: values stand in the order they are written, an
 * object's members each as its name, a string, and then its value. */
typedef struct litryn_json_value
{
    litryn_json_kind kind;
    bool escaped;         /* A string written with an escape. */
    size_t start, length; /* As written, its quotes or brackets with it. */
    size_t count;         /* An array's values, an object's members. */
    size_t after;         /* The place past it and all it holds. */
} litryn_json_value;

/* A text read whole. It borrows the bytes, which outlive it. */
typedef struct litryn_json
{
    const unsigned char *bytes;
    litryn_vector values; /* litryn_json_value; the whole text's is the first. */
} litryn_json;

/* No value: what a search that finds none gives. Every reader below takes it and finds nothing. */
#define LITRYN_JSON_NONE SIZE_MAX

/* Reads one value and nothing but space after it, however deep: LITRYN_ERROR_INVALID_ARGUMENT when
 * the bytes are not that. A failure leaves nothing to destroy. */
litryn_result litryn_json_read(litryn_allocator, const void *bytes, size_t length, litryn_json *);
void litryn_json_destroy(litryn_json *);

litryn_json_kind litryn_json_kind_of(const litryn_json *, size_t value);
/* The value of `object`'s first member called `name`. */
size_t litryn_json_member(const litryn_json *, size_t object, const char *name);
/* The first value of an array, and the one after `value` in the array of `count` values that begins
 * at `array`; NONE past the last. */
size_t litryn_json_first(const litryn_json *, size_t array);
size_t litryn_json_next(const litryn_json *, size_t array, size_t value);
/* Whether it is the string `text`. */
bool litryn_json_is(const litryn_json *, size_t value, const char *text);
/* A string's bytes, its escapes read, onto the end of `out` (a surrogate without its other half as
 * U+FFFD): LITRYN_ERROR_INVALID_ARGUMENT when it is no string. */
litryn_result litryn_json_text(const litryn_json *, size_t value, litryn_vector *out);
/* A value as it is written, `*length` bytes; NULL for none. */
const char *litryn_json_written(const litryn_json *, size_t value, size_t *length);
/* A number that is a whole one from zero up and fits: false for any other value. */
bool litryn_json_whole(const litryn_json *, size_t value, size_t *out);
#endif
