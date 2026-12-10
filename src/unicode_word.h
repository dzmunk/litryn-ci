#ifndef LITRYN_UNICODE_WORD_H
#define LITRYN_UNICODE_WORD_H
#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>

/* Byte-indexed segmentation facts, never source positions or edit permission.
 * BOUNDARY includes whitespace segments; START/END mark non-whitespace tokens. */
enum
{
    LITRYN_WORD_BOUNDARY = 1,
    LITRYN_WORD_START = 2,
    LITRYN_WORD_END = 4
};

typedef struct litryn_unicode_word_work
{
    size_t bytes, scalars, boundaries, visits;
} litryn_unicode_word_work;

/* Strict UTF-8, default Unicode 18 UAX29/49, no locale tailoring or allocation.
 * Caller supplies length+1 bytes, disjoint from input/work. All outputs remain
 * unchanged on failure. Limits reserve a conservative 96*(length+1) work bound;
 * actual byte/scalar/property visits are returned separately. */
litryn_result litryn_unicode_word_classify(const unsigned char *text, size_t length,
                                           unsigned char *edges, size_t capacity, size_t byte_limit,
                                           size_t visit_limit, litryn_unicode_word_work *out);
/* Whether classify would accept the text as strict UTF-8; *visits gains one per byte. Edges only
 * depend on the text between line feeds (classification resets after a newline), so a caller may
 * classify a validated text one line-feed segment at a time. */
bool litryn_unicode_word_valid(const unsigned char *text, size_t length, size_t *visits);
#endif
