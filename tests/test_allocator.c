#include "test.h"

#include <stdint.h>
#include <string.h>

/* The live allocations are an open-addressed table keyed by address (linear probing, deletion by
 * backward shift), so a test holding many live blocks pays a few probes per call rather than a
 * scan. The table lives in the system allocator, outside the counts a test checks: it doubles
 * before it is half full and is released with the last live allocation. Only a table that cannot
 * grow is a metadata error. A state whose allocations a test keeps to its exit (its fonts) is
 * static, so that the table stays reachable for the leak checker. */
static size_t home_slot(const void *memory, size_t capacity)
{
    /* Fibonacci hashing of the address without its alignment bits. */
    const uint64_t key = (uint64_t)(uintptr_t)memory >> 4;
    return (size_t)((key * UINT64_C(0x9e3779b97f4a7c15)) >> 32) % capacity;
}

static void place(test_allocation *records, size_t capacity, test_allocation record)
{
    size_t i = home_slot(record.memory, capacity);
    while (records[i].memory != NULL)
    {
        i = i + 1 == capacity ? 0 : i + 1;
    }
    records[i] = record;
}

static bool reserve_record(test_allocator_state *state)
{
    if (state->live_count < state->live_capacity / 2)
    {
        return true;
    }
    const size_t capacity = state->live_capacity == 0 ? 64 : state->live_capacity * 2;
    void *grown = NULL;
    if (capacity > SIZE_MAX / 2 / sizeof(test_allocation) ||
        litryn_allocate(litryn_allocator_system(), capacity * sizeof(test_allocation),
                        _Alignof(test_allocation), &grown) != LITRYN_OK)
    {
        return false;
    }
    test_allocation *records = grown;
    memset(records, 0, capacity * sizeof(test_allocation));
    for (size_t i = 0; i < state->live_capacity; ++i)
    {
        if (state->live[i].memory != NULL)
        {
            place(records, capacity, state->live[i]);
        }
    }
    if (state->live != NULL)
    {
        litryn_deallocate(litryn_allocator_system(), state->live,
                          state->live_capacity * sizeof(test_allocation),
                          _Alignof(test_allocation));
    }
    state->live = records;
    state->live_capacity = capacity;
    return true;
}

/* What fresh memory holds: as a count or an index, past every bound a check admits. Memory
 * sanitizer keeps knowing it as unwritten. */
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#define TEST_MEMORY_SANITIZER 1
#endif
#endif
static unsigned char fills[2] = {0xa5, 0x5a};

static void fill(void *memory, size_t size, unsigned char value)
{
#ifndef TEST_MEMORY_SANITIZER
    memset(memory, value, size);
#else
    (void)memory;
    (void)size;
    (void)value;
#endif
}

static void *filled_allocate(void *user, size_t size, size_t alignment)
{
    void *memory = NULL;
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    fill(memory, size, *(const unsigned char *)user);
    return memory;
}

static void filled_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    (void)user;
    litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
}

litryn_allocator test_allocator_filled(bool other)
{
    return (litryn_allocator){&fills[other], filled_allocate, filled_deallocate};
}

static void *tracked_allocate(void *user, size_t size, size_t alignment)
{
    test_allocator_state *state = user;
    void *memory = NULL;
    ++state->attempts;
    if (state->fail || state->attempts == state->fail_on_attempt)
    {
        return NULL;
    }
    if (!reserve_record(state))
    {
        state->metadata_error = true;
        return NULL;
    }
    if (litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    if (!state->unfilled)
    {
        fill(memory, size, fills[0]);
    }
    place(state->live, state->live_capacity, (test_allocation){memory, size, alignment});
    ++state->allocations;
    ++state->live_count;
    state->live_bytes += size;
    state->largest = size > state->largest ? size : state->largest;
    return memory;
}

static void tracked_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    test_allocator_state *state = user;
    const size_t capacity = state->live_capacity;
    test_allocation *records = state->live;
    size_t i = capacity == 0 ? 0 : home_slot(memory, capacity);
    for (size_t probes = 0; memory && probes < capacity && records[i].memory; ++probes)
    {
        if (records[i].memory == memory)
        {
            if (records[i].size != size || records[i].alignment != alignment)
            {
                state->metadata_error = true;
            }
            state->live_bytes -= records[i].size;
            litryn_deallocate(litryn_allocator_system(), memory, records[i].size,
                              records[i].alignment);
            /* Backward shift: each later record of the probe run whose home slot does not lie
             * cyclically in (hole, its slot] moves into the hole. */
            size_t hole = i;
            records[hole] = (test_allocation){0};
            for (size_t j = hole + 1 == capacity ? 0 : hole + 1; records[j].memory;
                 j = j + 1 == capacity ? 0 : j + 1)
            {
                const size_t home = home_slot(records[j].memory, capacity);
                const bool stays = hole <= j ? hole < home && home <= j : hole < home || home <= j;
                if (!stays)
                {
                    records[hole] = records[j];
                    records[j] = (test_allocation){0};
                    hole = j;
                }
            }
            ++state->deallocations;
            if (--state->live_count == 0)
            {
                litryn_deallocate(litryn_allocator_system(), records,
                                  capacity * sizeof(test_allocation), _Alignof(test_allocation));
                state->live = NULL;
                state->live_capacity = 0;
            }
            return;
        }
        i = i + 1 == capacity ? 0 : i + 1;
    }
    state->metadata_error = true;
}

size_t test_allocator_live_bytes(const test_allocator_state *state)
{
    return state->live_bytes;
}

size_t test_allocator_size(const test_allocator_state *state, const void *memory)
{
    const size_t capacity = state->live_capacity;
    size_t i = capacity == 0 || memory == NULL ? 0 : home_slot(memory, capacity);
    for (size_t probes = 0; memory && probes < capacity && state->live[i].memory; ++probes)
    {
        if (state->live[i].memory == memory)
        {
            return state->live[i].size;
        }
        i = i + 1 == capacity ? 0 : i + 1;
    }
    return 0;
}

litryn_allocator test_allocator_make(test_allocator_state *state)
{
    const litryn_allocator allocator = {state, tracked_allocate, tracked_deallocate};
    return allocator;
}

static void *recycle_allocate(void *user, size_t size, size_t alignment)
{
    test_recycler *r = user;
    for (size_t i = r->count; i-- > 0;)
    {
        if (r->held[i].size == size && r->held[i].alignment == alignment)
        {
            void *block = r->held[i].memory;
            memmove(&r->held[i], &r->held[i + 1], (r->count - i - 1) * sizeof(test_allocation));
            --r->count;
            return block;
        }
    }
    return r->under.allocate(r->under.user, size, alignment);
}

static void recycle_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    test_recycler *r = user;
    if (!memory)
    {
        return;
    }
    if (r->count == r->room)
    {
        r->under.deallocate(r->under.user, r->held[0].memory, r->held[0].size,
                            r->held[0].alignment);
        memmove(&r->held[0], &r->held[1], (r->room - 1) * sizeof(test_allocation));
        --r->count;
    }
    r->held[r->count++] = (test_allocation){memory, size, alignment};
}

litryn_allocator test_recycler_make(test_recycler *recycler)
{
    return (litryn_allocator){recycler, recycle_allocate, recycle_deallocate};
}

void test_recycler_release(test_recycler *recycler)
{
    for (size_t i = 0; i < recycler->count; ++i)
    {
        recycler->under.deallocate(recycler->under.user, recycler->held[i].memory,
                                   recycler->held[i].size, recycler->held[i].alignment);
    }
    recycler->count = 0;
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
    test_allocator_state other = {0};
    CHECK(litryn_allocator_same(allocator, test_allocator_make(&state)));
    CHECK(!litryn_allocator_same(allocator, test_allocator_make(&other)));
    CHECK(!litryn_allocator_same(allocator, invalid));
    litryn_allocator half = allocator;
    half.deallocate = NULL;
    CHECK(!litryn_allocator_same(allocator, half));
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
    /* Bookkeeping has no fixed capacity: many blocks live at once are each tracked, and the table
     * goes with the last of them. */
    {
        enum
        {
            HELD = 20000
        };

        static void *held[HELD];
        for (size_t i = 0; i < HELD; ++i)
        {
            CHECK(litryn_allocate(allocator, 8 + i % 24, 8, &held[i]) == LITRYN_OK);
        }
        CHECK(state.live_count == HELD && !state.metadata_error);
        CHECK(state.live_capacity >= 2 * HELD);
        for (size_t i = 0; i < HELD; i += 2)
        {
            litryn_deallocate(allocator, held[i], 8 + i % 24, 8);
        }
        for (size_t i = 1; i < HELD; i += 2)
        {
            litryn_deallocate(allocator, held[i], 8 + i % 24, 8);
        }
        CHECK(state.live == NULL && state.live_capacity == 0 && !state.metadata_error);
    }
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
