#ifndef LITRYN_TEXT_SEAM_H
#define LITRYN_TEXT_SEAM_H

#include "litryn/result.h"
#include <stdbool.h>
#include <stddef.h>

/* The Unicode seams of an edit read in displayed text: `left` is the kept text before it from a
 * grapheme boundary (its paragraph's start), of which only the end is read that decides them,
 * `typed` the text replacing it (may be empty) and `right` the kept text after it (its first
 * grapheme is enough). *out_apart is whether every seam between two nonempty parts is a grapheme
 * boundary of the one stateful stream they make, as the result shows it, and what is read of them
 * is strict UTF-8 (a typed tab is one U+0020). *out_joined is how many of `right`'s bytes continue
 * the grapheme before it (a combining mark joined to the letter before), 0 when that seam is a
 * boundary or a part is not UTF-8. */
litryn_result litryn_text_seam(const unsigned char *left, size_t left_length,
                               const unsigned char *typed, size_t typed_length,
                               const unsigned char *right, size_t right_length, bool *out_apart,
                               size_t *out_joined);

#endif
