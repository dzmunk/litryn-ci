#ifndef LITRYN_TESTS_TEXT_BYTES_H
#define LITRYN_TESTS_TEXT_BYTES_H
#include "test.h"
#include "text_itemize.h"
#include <string.h>

/* Byte `at` of a text, and those after it in its chunk: a long paragraph has more than one
 * (litryn_text_flow_part). At the text's end, no byte. */
static inline const unsigned char *text_at(const litryn_text_itemization_view *v, size_t at)
{
    litryn_text_cursor c = {0};
    return litryn_text_bytes_at(v, &c, at, at < v->utf8_length);
}

/* `length` bytes of one paragraph from `at` on as they show, in `out`: no digit of a number still
 * a 0 (litryn_text_digits). */
static inline bool text_as_shown(const litryn_text_itemization_view *v, size_t at, size_t length,
                                 char *out)
{
    litryn_text_cursor c = {0};
    litryn_vector held = {0};
    const unsigned char *bytes = NULL;
    CHECK(litryn_vector_init(&held, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const bool shown =
        litryn_text_shown_at(v, &c, at, length, &held, &bytes) == LITRYN_OK && (bytes || !length);
    if (shown && length)
    {
        memcpy(out, bytes, length);
    }
    litryn_vector_destroy(&held);
    return shown;
}

/* Whether the text's bytes from `at` on are these, whichever paragraphs hold them. */
static inline bool text_reads(const litryn_text_itemization_view *v, size_t at, const void *bytes,
                              size_t length)
{
    const unsigned char *expected = bytes;
    litryn_text_cursor c = {0};
    for (size_t i = 0; i < length; ++i)
    {
        const unsigned char *b = litryn_text_bytes_at(v, &c, at + i, 1);
        if (!b || *b != expected[i])
        {
            return false;
        }
    }
    return true;
}

/* Whether two texts read the same. */
static inline bool same_text(const litryn_text_itemization_view *a,
                             const litryn_text_itemization_view *b)
{
    litryn_text_cursor c = {0};
    litryn_text_cursor d = {0};
    bool same = a->utf8_length == b->utf8_length;
    for (size_t i = 0; same && i < a->utf8_length; ++i)
    {
        same = litryn_text_byte_at(a, &c, i) == litryn_text_byte_at(b, &d, i);
    }
    return same;
}

/* The whole text and a zero in `out`, as much of it as its capacity holds: `out`. */
static inline const char *text_copy(const litryn_text_itemization_view *v, char *out,
                                    size_t capacity)
{
    litryn_text_cursor c = {0};
    size_t length = 0;
    for (; length < v->utf8_length && length + 1 < capacity; ++length)
    {
        out[length] = (char)litryn_text_byte_at(v, &c, length);
    }
    out[length] = 0;
    return out;
}
#endif
