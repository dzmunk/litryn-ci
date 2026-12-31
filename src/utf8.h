#ifndef LITRYN_UTF8_H
#define LITRYN_UTF8_H
#include "litryn/types.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct litryn_utf8_decoder
{
    unsigned char bytes[4];
    size_t have;
    size_t need;
    bool valid;
} litryn_utf8_decoder;

/* Strict carry-state decoder. Initialize valid=true. Complete scalar bytes stay
 * in bytes until the next call; no storage pointers or allocation. */
bool litryn_utf8_decode_byte(litryn_utf8_decoder *decoder, unsigned char byte);
litryn_u32 litryn_utf8_decoded_scalar(const litryn_utf8_decoder *decoder);
size_t litryn_utf8_encode_scalar(litryn_u32 scalar, unsigned char bytes[4]);
/* The bytes of the well-formed scalar `bytes` starts with, or 0 when it starts with none. */
size_t litryn_utf8_scalar_at(const unsigned char *bytes, size_t length);
/* How many bytes `bytes` starts with that are well-formed scalars: all of them where it holds
 * nothing else. */
size_t litryn_utf8_well_formed_length(const unsigned char *bytes, size_t length);
/* The scalar those bytes, `length` of them, are. */
litryn_u32 litryn_utf8_scalar_of(const unsigned char *bytes, size_t length);
/* How many bytes `bytes` starts with that no well-formed UTF-8 holds, up to the first a scalar
 * starts at. */
size_t litryn_utf8_malformed_at(const unsigned char *bytes, size_t length);
/* The bytes of the character of text `bytes` starts with, or 0 when it starts with none: bytes no
 * well-formed UTF-8 holds, or a control character other than a tab, a line ending and U+0085
 * (LANGUAGE "Problems and their stand-ins"). */
size_t litryn_utf8_text_at(const unsigned char *bytes, size_t length);
/* How many bytes `bytes` starts with that are characters of text: all of them where it holds
 * nothing else. */
size_t litryn_utf8_text_length(const unsigned char *bytes, size_t length);
/* How many bytes `bytes` starts with that are characters of text and end no line
 * (litryn_utf8_line_end_at): those set as the characters they are. */
size_t litryn_utf8_set_length(const unsigned char *bytes, size_t length);
/* How many bytes `bytes` starts with that are no text, up to the first character of text: a run
 * of them is one atom of a text, one U+FFFD where it is set. */
size_t litryn_utf8_no_text_at(const unsigned char *bytes, size_t length);
/* What the first of a text's bytes show, *count bytes at *shown: a character of text itself, or
 * one U+FFFD for the run that is no text. Returns how many bytes of the text that is, 0 of none. */
size_t litryn_utf8_shown_at(const unsigned char *bytes, size_t length, const unsigned char **shown,
                            size_t *count);
/* The bytes of the character `bytes` starts with that ends a line of text (U+0085, U+2028 or
 * U+2029: LANGUAGE "\\space, \\newline, \\tab, \\nobreak, \\blankline, \\break"), or 0 when it
 * starts with none. */
size_t litryn_utf8_line_end_at(const unsigned char *bytes, size_t length);
#endif
