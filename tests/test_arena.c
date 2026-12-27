#include "test.h"

#include <stdint.h>
#include <string.h>

#include "litryn/arena.h"

static bool test_arena_boundaries(void)
{
    _Alignas(max_align_t) unsigned char backing[128];
    litryn_arena arena;
    int sentinel = 0;
    void *memory = &sentinel;
    void *first = NULL;
    CHECK(litryn_arena_init(&arena, backing, sizeof(backing)) == LITRYN_OK);
    CHECK(arena.used == 0 && arena.capacity == sizeof(backing));
    CHECK(litryn_arena_init(NULL, backing, sizeof(backing)) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_arena_init(&arena, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    if (_Alignof(max_align_t) > 1)
    {
        CHECK(litryn_arena_init(&arena, backing + 1, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(arena.data == backing && arena.capacity == sizeof(backing) && arena.used == 0);
    CHECK(litryn_arena_allocate(NULL, 1, 1, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_arena_allocate(&arena, 0, 1, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_arena_allocate(&arena, 1, 0, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_arena_allocate(&arena, 1, 3, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_arena_allocate(&arena, 1, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memory == &sentinel && arena.used == 0);
    CHECK(litryn_arena_allocate(&arena, 1, 1, &first) == LITRYN_OK);
    CHECK(first == backing);
    memset(first, 0x5a, 1);
    for (size_t alignment = 1; alignment <= _Alignof(max_align_t); alignment *= 2)
    {
        CHECK(litryn_arena_allocate(&arena, 1, alignment, &memory) == LITRYN_OK);
        CHECK((uintptr_t)memory % alignment == 0);
        memset(memory, 0xa5, 1);
    }
    CHECK(backing[0] == 0x5a);
    {
        const size_t used = arena.used;
        memory = &sentinel;
        CHECK(litryn_arena_allocate(&arena, SIZE_MAX, 1, &memory) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(arena.used == used && memory == &sentinel);
        CHECK(litryn_arena_allocate(&arena, arena.capacity - used, 1, &memory) == LITRYN_OK);
        CHECK(arena.used == arena.capacity);
        memory = &sentinel;
        CHECK(litryn_arena_allocate(&arena, 1, 1, &memory) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(memory == &sentinel && arena.used == arena.capacity);
    }
    litryn_arena_reset(&arena);
    CHECK(arena.used == 0 && backing[0] == 0x5a);
    CHECK(litryn_arena_allocate(&arena, sizeof(backing), 1, &memory) == LITRYN_OK);
    CHECK(memory == first);
    /* Alignment padding itself can exhaust a buffer. */
    CHECK(litryn_arena_init(&arena, backing, _Alignof(max_align_t)) == LITRYN_OK);
    CHECK(litryn_arena_allocate(&arena, 1, 1, &memory) == LITRYN_OK);
    memory = &sentinel;
    CHECK(litryn_arena_allocate(&arena, 1, _Alignof(max_align_t), &memory) ==
          LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(arena.used == 1 && memory == &sentinel);
    CHECK(litryn_arena_init(&arena, NULL, 0) == LITRYN_OK);
    CHECK(litryn_arena_allocate(&arena, 1, 1, &memory) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(arena.used == 0 && memory == &sentinel);
    litryn_arena_reset(NULL);
    return true;
}

static bool test_arena_allocator_and_typed_storage(void)
{
    test_allocator_state state = {0};
    const litryn_allocator backing_allocator = test_allocator_make(&state);
    litryn_arena arena;
    litryn_allocator allocator;
    void *backing = NULL;
    void *memory = NULL;
    const size_t capacity = 4 * sizeof(max_align_t);
    CHECK(litryn_allocate(backing_allocator, capacity, _Alignof(max_align_t), &backing) ==
          LITRYN_OK);
    CHECK(litryn_arena_init(&arena, backing, capacity) == LITRYN_OK);
    allocator = litryn_arena_allocator(&arena);
    CHECK(litryn_allocate(allocator, sizeof(long double), _Alignof(long double), &memory) ==
          LITRYN_OK);
    {
        long double *value = memory;
        const size_t used = arena.used;
        *value = 1.25L;
        CHECK(*value == 1.25L);
        litryn_deallocate(allocator, memory, sizeof(long double), _Alignof(long double));
        CHECK(arena.used == used && state.live_count == 1);
    }
    CHECK(litryn_allocate(allocator, capacity, 1, &memory) == LITRYN_ERROR_OUT_OF_MEMORY);
    litryn_arena_reset(&arena);
    CHECK(litryn_allocate(allocator, capacity, 1, &memory) == LITRYN_OK);
    CHECK(memory == backing);
    litryn_arena_reset(&arena);
    litryn_deallocate(backing_allocator, backing, capacity, _Alignof(max_align_t));
    CHECK(state.live_count == 0 && !state.metadata_error);
    return true;
}

bool test_arena(void)
{
    CHECK(test_arena_boundaries());
    CHECK(test_arena_allocator_and_typed_storage());
    return true;
}
