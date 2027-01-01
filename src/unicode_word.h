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

/* Default Unicode 18 UAX29/49 word edges of strict UTF-8 text, which every evaluated text is: no
 * locale tailoring or allocation. Offsets [from, to] of the text take the edges the whole text
 * gives them, edges[0] being `from`'s; the text around them is read only as far as a rule reads.
 * The work is added to *work, and more than visit_limit visits of it are LITRYN_ERROR_LIMIT, the
 * edges then of no use. */
litryn_result litryn_unicode_word_classify(const unsigned char *text, size_t length, size_t from,
                                           size_t to, unsigned char *edges, size_t visit_limit,
                                           litryn_unicode_word_work *work);
/* The same for its sentence boundaries (SB1..SB998), LITRYN_SENTENCE_BOUNDARY. */
litryn_result litryn_unicode_sentence_classify(const unsigned char *text, size_t length,
                                               size_t from, size_t to, unsigned char *edges,
                                               size_t visit_limit, litryn_unicode_word_work *work);
/* Widens [*from, *to] to all the offsets whose word edges can be other when the text between the
 * two is. */
void litryn_unicode_word_around(const unsigned char *text, size_t length, size_t *from, size_t *to,
                                litryn_unicode_word_work *work);
/* The same for sentence boundaries. */
void litryn_unicode_sentence_around(const unsigned char *text, size_t length, size_t *from,
                                    size_t *to, litryn_unicode_word_work *work);
/* The strict UTF-8 scalar `text` starts with, as typing's Undo steps class it (EDITOR_APP "Typing
 * and Undo"): its byte length (0 when the text does not start with one) and *letter, whether it is
 * part of a word: Word_Break ALetter, Hebrew_Letter, Katakana, Numeric, ExtendNumLet, Extend,
 * Format, ZWJ or Regional_Indicator, or Other past Latin-1 outside the punctuation and symbol
 * blocks (U+2000-2BFF, 2E00-2E7F, 3000-303F, FE10-FE1F, FE30-FE6F and the fullwidth ASCII
 * punctuation), so Han, Hiragana and Thai are letters; spaces and punctuation are not. */
size_t litryn_unicode_word_typed(const unsigned char *text, size_t length, bool *letter);
/* Whether the scalar strict UTF-8 text starts with is of one grapheme with a space before it (UAX
 * #29 GB9 and GB9a), and whether the one it ends with is of one with a space after it (GB9b). */
bool litryn_unicode_joins_before(const unsigned char *text, size_t length);
bool litryn_unicode_joins_after(const unsigned char *text, size_t length);
#endif
