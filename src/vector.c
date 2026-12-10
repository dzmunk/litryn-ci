#include "litryn/vector.h"

#include <stdint.h>
#include <string.h>

litryn_result litryn_vector_init(litryn_vector *vector, litryn_allocator allocator,
                                 size_t element_size, size_t alignment)
{
    if (vector == NULL || !litryn_allocator_is_valid(allocator) || element_size == 0 ||
        !litryn_alignment_is_supported(alignment) || element_size % alignment != 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    vector->data = NULL;
    vector->length = 0;
    vector->capacity = 0;
    vector->element_size = element_size;
    vector->alignment = alignment;
    vector->allocator = allocator;
    return LITRYN_OK;
}

litryn_result litryn_vector_reserve(litryn_vector *vector, size_t capacity)
{
    size_t new_capacity;
    size_t limit;
    void *memory = NULL;
    litryn_result result;
    if (vector == NULL || vector->element_size == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (capacity <= vector->capacity)
    {
        return LITRYN_OK;
    }
    limit = SIZE_MAX / vector->element_size;
    if (capacity > limit)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    new_capacity = vector->capacity == 0 ? 1 : vector->capacity;
    while (new_capacity < capacity)
    {
        if (new_capacity > limit / 2)
        {
            new_capacity = capacity;
            break;
        }
        new_capacity *= 2;
    }
    result = litryn_allocate(vector->allocator, new_capacity * vector->element_size,
                             vector->alignment, &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (vector->length != 0)
    {
        memcpy(memory, vector->data, vector->length * vector->element_size);
    }
    litryn_deallocate(vector->allocator, vector->data, vector->capacity * vector->element_size,
                      vector->alignment);
    vector->data = memory;
    vector->capacity = new_capacity;
    return LITRYN_OK;
}

litryn_result litryn_vector_reserve_exact(litryn_vector *vector, size_t capacity)
{
    void *memory = NULL;
    if (vector == NULL || vector->element_size == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (capacity <= vector->capacity)
    {
        return LITRYN_OK;
    }
    if (capacity > SIZE_MAX / vector->element_size)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    const litryn_result result = litryn_allocate(vector->allocator, capacity * vector->element_size,
                                                 vector->alignment, &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    if (vector->length != 0)
    {
        memcpy(memory, vector->data, vector->length * vector->element_size);
    }
    litryn_deallocate(vector->allocator, vector->data, vector->capacity * vector->element_size,
                      vector->alignment);
    vector->data = memory;
    vector->capacity = capacity;
    return LITRYN_OK;
}

litryn_result litryn_vector_shrink_exact(litryn_vector *vector)
{
    if (vector == NULL || vector->element_size == 0)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (vector->length == vector->capacity || vector->length == 0)
    {
        return LITRYN_OK;
    }
    void *memory = NULL;
    const litryn_result result = litryn_allocate(
        vector->allocator, vector->length * vector->element_size, vector->alignment, &memory);
    if (result != LITRYN_OK)
    {
        return result;
    }
    memcpy(memory, vector->data, vector->length * vector->element_size);
    litryn_deallocate(vector->allocator, vector->data, vector->capacity * vector->element_size,
                      vector->alignment);
    vector->data = memory;
    vector->capacity = vector->length;
    return LITRYN_OK;
}

litryn_result litryn_vector_append(litryn_vector *vector, const void *elements, size_t count)
{
    litryn_result result;
    if (vector == NULL || vector->element_size == 0 || (elements == NULL && count != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    if (count == 0)
    {
        return LITRYN_OK;
    }
    /* Growth is the uncommon case: an append into capacity it has costs one comparison. */
    if (count > vector->capacity - vector->length)
    {
        if (count > SIZE_MAX - vector->length)
        {
            return LITRYN_ERROR_OVERFLOW;
        }
        result = litryn_vector_reserve(vector, vector->length + count);
        if (result != LITRYN_OK)
        {
            return result;
        }
    }
    memcpy((unsigned char *)vector->data + vector->length * vector->element_size, elements,
           count * vector->element_size);
    vector->length += count;
    return LITRYN_OK;
}

void litryn_vector_clear(litryn_vector *vector)
{
    if (vector != NULL)
    {
        vector->length = 0;
    }
}

void litryn_vector_destroy(litryn_vector *vector)
{
    if (vector != NULL)
    {
        litryn_deallocate(vector->allocator, vector->data, vector->capacity * vector->element_size,
                          vector->alignment);
        *vector = (litryn_vector){0};
    }
}
