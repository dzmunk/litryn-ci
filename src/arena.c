#include "litryn/arena.h"

#include <stdint.h>

litryn_result litryn_arena_init(litryn_arena *arena, void *memory, size_t capacity)
{
    if (arena == NULL || (memory == NULL && capacity != 0) ||
        (memory != NULL && (uintptr_t)memory % _Alignof(max_align_t) != 0))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    arena->data = memory;
    arena->capacity = capacity;
    arena->used = 0;
    return LITRYN_OK;
}

litryn_result litryn_arena_allocate(litryn_arena *arena, size_t size, size_t alignment,
                                    void **out_memory)
{
    size_t padding;
    size_t remaining;
    if (arena == NULL || out_memory == NULL || size == 0 ||
        !litryn_alignment_is_supported(alignment))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    padding = (alignment - arena->used % alignment) % alignment;
    remaining = arena->capacity - arena->used;
    if (padding > remaining || size > remaining - padding)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    *out_memory = arena->data + arena->used + padding;
    arena->used += padding + size;
    return LITRYN_OK;
}

void litryn_arena_reset(litryn_arena *arena)
{
    if (arena != NULL)
    {
        arena->used = 0;
    }
}

static void *arena_allocate(void *user, size_t size, size_t alignment)
{
    void *memory = NULL;
    (void)litryn_arena_allocate(user, size, alignment, &memory);
    return memory;
}

static void arena_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    (void)user;
    (void)memory;
    (void)size;
    (void)alignment;
}

litryn_allocator litryn_arena_allocator(litryn_arena *arena)
{
    const litryn_allocator allocator = {
        .user = arena,
        .allocate = arena_allocate,
        .deallocate = arena_deallocate,
    };
    return allocator;
}
