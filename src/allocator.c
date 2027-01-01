#include "litryn/allocator.h"

#include <stdlib.h>

bool litryn_alignment_is_supported(size_t alignment)
{
    return alignment != 0 && (alignment & (alignment - 1)) == 0 &&
           alignment <= _Alignof(max_align_t) && _Alignof(max_align_t) % alignment == 0;
}

bool litryn_allocator_is_valid(litryn_allocator allocator)
{
    return allocator.allocate != NULL && allocator.deallocate != NULL;
}

bool litryn_allocator_same(litryn_allocator a, litryn_allocator b)
{
    return a.user == b.user && a.allocate == b.allocate && a.deallocate == b.deallocate;
}

litryn_result litryn_allocate(litryn_allocator allocator, size_t size, size_t alignment,
                              void **out_memory)
{
    void *memory;
    if (!litryn_allocator_is_valid(allocator) || size == 0 ||
        !litryn_alignment_is_supported(alignment) || out_memory == NULL)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    memory = allocator.allocate(allocator.user, size, alignment);
    if (memory == NULL)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out_memory = memory;
    return LITRYN_OK;
}

void litryn_deallocate(litryn_allocator allocator, void *memory, size_t size, size_t alignment)
{
    if (memory != NULL)
    {
        allocator.deallocate(allocator.user, memory, size, alignment);
    }
}

static void *system_allocate(void *user, size_t size, size_t alignment)
{
    (void)user;
    (void)alignment;
    return malloc(size);
}

static void system_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    (void)user;
    (void)size;
    (void)alignment;
    free(memory);
}

litryn_allocator litryn_allocator_system(void)
{
    const litryn_allocator allocator = {
        .user = NULL,
        .allocate = system_allocate,
        .deallocate = system_deallocate,
    };
    return allocator;
}
