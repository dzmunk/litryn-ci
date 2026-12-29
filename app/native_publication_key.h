/* Scalar encoding shared by the publication's input and geometry keys. */
#ifndef LITRYN_NATIVE_PUBLICATION_KEY_H
#define LITRYN_NATIVE_PUBLICATION_KEY_H

#include "native_publication_internal.h"

static inline litryn_result key_word(litryn_vector *key, litryn_u64 word)
{
    return litryn_vector_append(key, &word, sizeof(word));
}

static inline litryn_result key_length(litryn_vector *key, litryn_quantity_length q)
{
    TRY(key_word(key, q.absolute.numerator));
    TRY(key_word(key, q.absolute.denominator));
    TRY(key_word(key, q.absolute.negative));
    TRY(key_word(key, q.em.numerator));
    TRY(key_word(key, q.em.denominator));
    return key_word(key, q.em.negative);
}

#endif
