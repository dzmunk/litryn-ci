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
#endif
