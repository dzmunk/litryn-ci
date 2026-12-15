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
    LITRYN_WORD_END = 4,
    /* A sentence boundary (litryn_unicode_sentence_classify), beside the word bits. */
    LITRYN_SENTENCE_BOUNDARY = 8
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
/* Default Unicode 18 UAX29/49 sentence boundaries (SB1..SB998) of strict UTF-8 text, no locale
 * tailoring or allocation: sets LITRYN_SENTENCE_BOUNDARY at each boundary offset of edges (length+1
 * bytes) and clears it elsewhere, leaving the other bits. The same admission as classify: a
 * 96*(length+1) work reservation; outputs unchanged on failure. */
litryn_result litryn_unicode_sentence_classify(const unsigned char *text, size_t length,
                                               unsigned char *edges, size_t capacity,
                                               size_t byte_limit, size_t visit_limit,
                                               litryn_unicode_word_work *out);
/* Whether classify would accept the text as strict UTF-8; *visits gains one per byte. Edges only
 * depend on the text between line feeds (classification resets after a newline), so a caller may
 * classify a validated text one line-feed segment at a time. */
bool litryn_unicode_word_valid(const unsigned char *text, size_t length, size_t *visits);
/* The strict UTF-8 scalar `text` starts with, as typing's Undo steps class it (EDITOR_APP "Typing
 * and Undo"): its byte length (0 when the text does not start with one) and *letter, whether it is
 * part of a word: Word_Break ALetter, Hebrew_Letter, Katakana, Numeric, ExtendNumLet, Extend,
 * Format, ZWJ or Regional_Indicator, or Other past Latin-1 outside the punctuation and symbol
 * blocks (U+2000-2BFF, 2E00-2E7F, 3000-303F, FE10-FE1F, FE30-FE6F and the fullwidth ASCII
 * punctuation), so Han, Hiragana and Thai are letters; spaces and punctuation are not. */
size_t litryn_unicode_word_typed(const unsigned char *text, size_t length, bool *letter);
#endif
