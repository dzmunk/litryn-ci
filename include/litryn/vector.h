#ifndef LITRYN_VECTOR_H
#define LITRYN_VECTOR_H

#include "litryn/allocator.h"

#include <string.h>

/* Contiguous, trivially byte-relocatable elements; no destructors or stable
 * element addresses. For bytes use element_size = alignment = 1. Fields are
 * readable but caller-read-only. Do not shallow-copy a live vector. */
typedef struct litryn_vector
{
    void *data;
    size_t length;
    size_t capacity;
    size_t element_size;
    size_t alignment;
    litryn_allocator allocator;
} litryn_vector;

/* element_size > 0 and divisible by alignment. Initialize only a fresh or
 * destroyed vector. Failure leaves *vector unchanged. Descriptor is copied;
 * allocator.user remains borrowed until destruction. */
litryn_result litryn_vector_init(litryn_vector *vector, litryn_allocator allocator,
                                 size_t element_size, size_t alignment);

/* All fallible operations leave the vector unchanged on failure. A successful
 * growth invalidates every pointer into data. Count/capacity units are elements. */
litryn_result litryn_vector_reserve(litryn_vector *vector, size_t capacity);

/* Like reserve, but a growth allocates exactly `capacity` elements rather than the next power
 * of two: for a large buffer whose final size is known, which would otherwise hold up to twice
 * its bytes. Later appends past it grow as usual. */
litryn_result litryn_vector_reserve_exact(litryn_vector *vector, size_t capacity);

/* Gives back the capacity beyond the length: the elements move to an allocation of exactly their
 * size. For a buffer that is kept once complete. On failure the vector is unchanged. */
litryn_result litryn_vector_shrink_exact(litryn_vector *vector);

/* Copies count elements. count == 0 permits NULL elements. For nonzero count,
 * elements must identify readable bytes outside both the vector object and its
 * backing allocation (self-append is not supported). */
litryn_result litryn_vector_append(litryn_vector *vector, const void *elements, size_t count);

/* Appends the one element at `element`, of `element_size` bytes: pass sizeof of the element's own
 * type, so that the copy into capacity the vector already has is inline and of a size known where
 * it is called. A size other than the vector's element_size is LITRYN_ERROR_INVALID_ARGUMENT and
 * leaves the vector unchanged; otherwise it is litryn_vector_append(vector, element, 1), growth
 * and failures included. */
static inline litryn_result litryn_vector_push(litryn_vector *vector, const void *element,
                                               size_t element_size)
{
    if (vector != NULL && element != NULL && vector->element_size == element_size &&
        vector->length < vector->capacity)
    {
        memcpy((unsigned char *)vector->data + vector->length * element_size, element,
               element_size);
        ++vector->length;
        return LITRYN_OK;
    }
    if (vector != NULL && vector->element_size != element_size)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return litryn_vector_append(vector, element, 1);
}

/* Retains capacity; invalidates logical elements without zeroing their bytes. */
void litryn_vector_clear(litryn_vector *vector);

/* Releases backing and zeros the descriptor. NULL and a zeroed/destroyed
 * descriptor are safe. The vector owns bytes, not resources inside elements. */
void litryn_vector_destroy(litryn_vector *vector);

#endif
