#ifndef LITRYN_STORY_KEY_WORDS_H
#define LITRYN_STORY_KEY_WORDS_H
#include "litryn/vector.h"
#include "quantity.h"

/* The words the numbers of a story's key are written in: of what its evaluation reads
 * (story_inputs.c), and of the pages and frames a publication sets it on
 * (native_publication_geometry.c). */

static inline litryn_result key_word(litryn_vector *key, litryn_u64 word)
{
    return litryn_vector_append(key, &word, sizeof(word));
}

static inline litryn_result key_length(litryn_vector *key, litryn_quantity_length q)
{
    const litryn_u64 words[] = {q.absolute.numerator, q.absolute.denominator, q.absolute.negative,
                                q.em.numerator,       q.em.denominator,       q.em.negative};
    return litryn_vector_append(key, words, sizeof(words));
}

#endif
