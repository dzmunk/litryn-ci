#ifndef LITRYN_UNICODE_WORD_DATA_H
#define LITRYN_UNICODE_WORD_DATA_H
#include "litryn/types.h"
#include <stddef.h>

typedef struct litryn_unicode_word_property
{
    litryn_u32 first, last;
    unsigned value;
} litryn_unicode_word_property;

extern const litryn_unicode_word_property litryn_unicode_word_properties[];
extern const size_t litryn_unicode_word_property_count;
#endif
