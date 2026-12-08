#include "test.h"

#include <stdint.h>
#include <string.h>

static void *tracked_allocate(void *user, size_t size, size_t alignment)
{
    test_allocator_state *state = user;
    void *memory = NULL;
    ++state->attempts;
    if (state->fail || state->attempts == state->fail_on_attempt)
    {
        return NULL;
    }
    test_allocation *records = state->tracking ? state->tracking : state->live;
    const size_t capacity =
        state->tracking ? state->tracking_capacity : sizeof(state->live) / sizeof(state->live[0]);
    for (size_t i = 0; i < capacity; ++i)
    {
        if (records[i].memory == NULL)
        {
            if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
            {
                return NULL;
            }
            records[i] = (test_allocation){memory, size, alignment};
            ++state->allocations;
            ++state->live_count;
            return memory;
        }
    }
    state->metadata_error = true;
    return NULL;
}

static void tracked_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    test_allocator_state *state = user;
    test_allocation *records = state->tracking ? state->tracking : state->live;
    const size_t capacity =
        state->tracking ? state->tracking_capacity : sizeof(state->live) / sizeof(state->live[0]);
    for (size_t i = 0; i < capacity; ++i)
    {
        const test_allocation record = records[i];
        if (record.memory == memory)
        {
            if (record.size != size || record.alignment != alignment)
            {
                state->metadata_error = true;
            }
            litryn_deallocate(litryn_allocator_system(), memory, record.size, record.alignment);
            records[i] = (test_allocation){0};
            ++state->deallocations;
            --state->live_count;
            return;
        }
    }
    state->metadata_error = true;
}

litryn_allocator test_allocator_make(test_allocator_state *state)
{
    const litryn_allocator allocator = {state, tracked_allocate, tracked_deallocate};
    return allocator;
}

bool test_allocator(void)
{
    test_allocator_state state = {0};
    litryn_allocator allocator = test_allocator_make(&state);
    const litryn_allocator invalid = {0};
    int sentinel = 0;
    void *memory = &sentinel;
    CHECK(litryn_allocator_is_valid(allocator));
    CHECK(!litryn_allocator_is_valid(invalid));
    CHECK(litryn_alignment_is_supported(1));
    CHECK(litryn_alignment_is_supported(_Alignof(max_align_t)));
    CHECK(!litryn_alignment_is_supported(0));
    CHECK(!litryn_alignment_is_supported(3));
    CHECK(!litryn_alignment_is_supported(SIZE_MAX));
    CHECK(!litryn_alignment_is_supported(_Alignof(max_align_t) * 2));
    CHECK(litryn_allocate(invalid, 1, 1, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    allocator.deallocate = NULL;
    CHECK(litryn_allocate(allocator, 1, 1, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    allocator = test_allocator_make(&state);
    CHECK(litryn_allocate(allocator, 0, 1, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_allocate(allocator, 1, 0, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_allocate(allocator, 1, 3, &memory) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_allocate(allocator, 1, 1, NULL) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(memory == &sentinel && state.attempts == 0);
    state.fail = true;
    CHECK(litryn_allocate(allocator, 4, 1, &memory) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(memory == &sentinel && state.attempts == 1);
    state.fail = false;
    /* Odd byte counts need not be a multiple of alignment. */
    for (size_t alignment = 1; alignment <= _Alignof(max_align_t); alignment *= 2)
    {
        CHECK(litryn_allocate(allocator, 3, alignment, &memory) == LITRYN_OK);
        CHECK((uintptr_t)memory % alignment == 0);
        memset(memory, 0x5a, 3);
        litryn_deallocate(allocator, memory, 3, alignment);
    }
    litryn_deallocate(invalid, NULL, 0, 0);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    CHECK(strcmp(litryn_result_string(LITRYN_OK), "success") == 0);
    CHECK(strcmp(litryn_result_string(LITRYN_ERROR_INVALID_ARGUMENT), "invalid argument") == 0);
    CHECK(strcmp(litryn_result_string(LITRYN_ERROR_OUT_OF_MEMORY), "out of memory") == 0);
    CHECK(strcmp(litryn_result_string(LITRYN_ERROR_OVERFLOW), "size overflow") == 0);
    CHECK(strcmp(litryn_result_string(LITRYN_ERROR_LIMIT), "limit reached") == 0);
    CHECK(strcmp(litryn_result_string(LITRYN_ERROR_REVISION_MISMATCH), "revision mismatch") == 0);
    CHECK(strcmp(litryn_result_string((litryn_result)999), "unknown result") == 0);
    return true;
}
