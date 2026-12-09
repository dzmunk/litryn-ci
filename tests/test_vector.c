#include "test.h"

#include <stdint.h>
#include <string.h>

#include "litryn/arena.h"
#include "litryn/vector.h"

typedef struct sample_record
{
    uint32_t id;
    double value;
} sample_record;

static bool test_vector_growth(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_vector vector;
    CHECK(litryn_vector_init(&vector, allocator, sizeof(sample_record), _Alignof(sample_record)) ==
          LITRYN_OK);
    CHECK(vector.data == NULL && vector.length == 0 && vector.capacity == 0);
    CHECK(state.attempts == 0);
    CHECK(litryn_vector_reserve(&vector, 0) == LITRYN_OK && state.attempts == 0);
    CHECK(litryn_vector_append(&vector, NULL, 0) == LITRYN_OK);
    for (uint32_t i = 0; i < 257; ++i)
    {
        const sample_record record = {i, (double)i + 0.5};
        CHECK(litryn_vector_append(&vector, &record, 1) == LITRYN_OK);
    }
    CHECK(vector.length == 257 && vector.capacity >= 257);
    CHECK((uintptr_t)vector.data % _Alignof(sample_record) == 0);
    {
        const sample_record *records = vector.data;
        void *data = vector.data;
        const size_t capacity = vector.capacity;
        const size_t attempts = state.attempts;
        for (size_t i = 0; i < vector.length; ++i)
        {
            CHECK(records[i].id == i && records[i].value == (double)i + 0.5);
        }
        CHECK(litryn_vector_reserve(&vector, capacity) == LITRYN_OK);
        CHECK(litryn_vector_reserve(&vector, 1) == LITRYN_OK);
        CHECK(vector.data == data && state.attempts == attempts);
        litryn_vector_clear(&vector);
        CHECK(vector.length == 0 && vector.capacity == capacity && vector.data == data);
        {
            const sample_record replacement = {999, 3.5};
            CHECK(litryn_vector_append(&vector, &replacement, 1) == LITRYN_OK);
            records = vector.data;
            CHECK(records[0].id == 999 && records[0].value == 3.5);
            CHECK(state.attempts == attempts);
        }
    }
    CHECK(state.live_count == 1 && !state.metadata_error);
    litryn_vector_destroy(&vector);
    CHECK(vector.data == NULL && vector.length == 0 && vector.capacity == 0);
    CHECK(vector.element_size == 0 && vector.allocator.allocate == NULL);
    litryn_vector_destroy(&vector);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    CHECK(litryn_vector_init(&vector, allocator, 1, 1) == LITRYN_OK);
    litryn_vector_destroy(&vector);
    return true;
}

static bool test_vector_failures(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    const litryn_allocator invalid = {0};
    litryn_vector vector = {0};
    const uint32_t values[] = {7, 11, 13};
    CHECK(litryn_vector_init(NULL, allocator, 1, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_init(&vector, invalid, 1, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_init(&vector, allocator, 0, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_init(&vector, allocator, 1, 0) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_init(&vector, allocator, 3, 2) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(vector.element_size == 0 && vector.data == NULL && state.attempts == 0);
    CHECK(litryn_vector_reserve(NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_reserve(&vector, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_append(&vector, values, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_append(NULL, values, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_vector_init(&vector, allocator, sizeof(uint32_t), _Alignof(uint32_t)) ==
          LITRYN_OK);
    state.fail = true;
    CHECK(litryn_vector_append(&vector, values, 1) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(vector.data == NULL && vector.length == 0 && vector.capacity == 0);
    state.fail = false;
    CHECK(litryn_vector_append(&vector, values, 3) == LITRYN_OK);
    {
        void *data = vector.data;
        const size_t capacity = vector.capacity;
        const size_t attempts = state.attempts;
        CHECK(litryn_vector_append(&vector, NULL, 1) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_vector_reserve(&vector, SIZE_MAX / sizeof(uint32_t) + 1) ==
              LITRYN_ERROR_OVERFLOW);
        CHECK(litryn_vector_append(&vector, values, SIZE_MAX) == LITRYN_ERROR_OVERFLOW);
        CHECK(litryn_vector_append(&vector, values, SIZE_MAX / sizeof(uint32_t)) ==
              LITRYN_ERROR_OVERFLOW);
        CHECK(state.attempts == attempts);
        state.fail = true;
        CHECK(litryn_vector_reserve(&vector, capacity + 1) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(litryn_vector_append(&vector, values, 3) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(vector.data == data && vector.capacity == capacity && vector.length == 3);
        CHECK(memcmp(vector.data, values, sizeof(values)) == 0);
        CHECK(state.live_count == 1 && !state.metadata_error);
        state.fail = false;
        CHECK(litryn_vector_append(&vector, values, 3) == LITRYN_OK);
        CHECK(vector.length == 6);
        CHECK(memcmp(vector.data, values, sizeof(values)) == 0);
        CHECK(memcmp((unsigned char *)vector.data + sizeof(values), values, sizeof(values)) == 0);
    }
    litryn_vector_destroy(&vector);
    /* Requests near SIZE_MAX must reach the failing allocator without wrapping
     * the geometric growth loop. No giant real allocation is attempted. */
    CHECK(litryn_vector_init(&vector, allocator, 1, 1) == LITRYN_OK);
    state.fail = true;
    CHECK(litryn_vector_reserve(&vector, SIZE_MAX) == LITRYN_ERROR_OUT_OF_MEMORY);
    CHECK(vector.data == NULL && vector.capacity == 0);
    litryn_vector_destroy(&vector);
    litryn_vector_destroy(NULL);
    litryn_vector_clear(NULL);
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

/* litryn_vector_push is litryn_vector_append of one element: it copies inline while there is
 * room, grows as append does, and refuses an element of another size, a missing element or
 * vector, a failed allocation and a length at the limit, each leaving the vector unchanged. */
static bool test_vector_push(void)
{
    test_allocator_state state = {0};
    const litryn_allocator allocator = test_allocator_make(&state);
    litryn_vector vector;
    CHECK(litryn_vector_init(&vector, allocator, sizeof(sample_record), _Alignof(sample_record)) ==
          LITRYN_OK);
    for (uint32_t i = 0; i < 100; ++i)
    {
        const sample_record record = {i, (double)i * 2.0};
        CHECK(litryn_vector_push(&vector, &record, sizeof(record)) == LITRYN_OK);
        CHECK(vector.length == i + 1 && vector.capacity >= vector.length);
    }
    for (uint32_t i = 0; i < 100; ++i)
    {
        const sample_record *records = vector.data;
        CHECK(records[i].id == i && records[i].value == (double)i * 2.0);
    }
    {
        void *data = vector.data;
        const size_t length = vector.length;
        const size_t capacity = vector.capacity;
        const size_t attempts = state.attempts;
        const uint32_t small = 5;
        CHECK(litryn_vector_push(&vector, &small, sizeof(small)) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_vector_push(&vector, NULL, sizeof(sample_record)) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(litryn_vector_push(NULL, &small, sizeof(small)) == LITRYN_ERROR_INVALID_ARGUMENT);
        CHECK(vector.data == data && vector.length == length && vector.capacity == capacity);
        CHECK(state.attempts == attempts);
        /* Fill to capacity, then a failed growth. */
        while (vector.length < vector.capacity)
        {
            const sample_record record = {(uint32_t)vector.length, 0.0};
            CHECK(litryn_vector_push(&vector, &record, sizeof(record)) == LITRYN_OK);
        }
        CHECK(vector.data == data && state.attempts == attempts);
        state.fail = true;
        const sample_record extra = {7, 7.0};
        CHECK(litryn_vector_push(&vector, &extra, sizeof(extra)) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(vector.data == data && vector.length == capacity && vector.capacity == capacity);
        state.fail = false;
        CHECK(litryn_vector_push(&vector, &extra, sizeof(extra)) == LITRYN_OK);
        CHECK(vector.length == capacity + 1 && vector.capacity > capacity);
        const sample_record *records = vector.data;
        CHECK(records[0].id == 0 && records[99].value == 198.0 && records[capacity].id == 7);
    }
    CHECK(state.live_count == 1 && !state.metadata_error);
    litryn_vector_destroy(&vector);
    {
        const uint32_t value = 1;
        CHECK(litryn_vector_push(&vector, &value, sizeof(value)) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    /* A full vector at the largest length refuses the next element as an overflow, before any
     * allocation; the descriptor is made by hand, its bytes never touched. */
    {
        unsigned char byte = 0;
        litryn_vector full = {.data = &byte,
                              .length = SIZE_MAX,
                              .capacity = SIZE_MAX,
                              .element_size = 1,
                              .alignment = 1,
                              .allocator = allocator};
        CHECK(litryn_vector_push(&full, &byte, 1) == LITRYN_ERROR_OVERFLOW);
        CHECK(litryn_vector_append(&full, &byte, 1) == LITRYN_ERROR_OVERFLOW);
        CHECK(full.data == &byte && full.length == SIZE_MAX && full.capacity == SIZE_MAX);
    }
    CHECK(state.live_count == 0 && state.allocations == state.deallocations);
    CHECK(!state.metadata_error);
    return true;
}

static bool test_bytes_and_arena(void)
{
    _Alignas(max_align_t) unsigned char backing[32];
    litryn_arena arena;
    litryn_vector bytes;
    const unsigned char binary[] = {0, 0xff, 0, 0x7f};
    CHECK(litryn_arena_init(&arena, backing, sizeof(backing)) == LITRYN_OK);
    CHECK(litryn_vector_init(&bytes, litryn_arena_allocator(&arena), 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_append(&bytes, binary, sizeof(binary)) == LITRYN_OK);
    CHECK(litryn_vector_append(&bytes, binary, sizeof(binary)) == LITRYN_OK);
    CHECK(bytes.length == 8 && memcmp(bytes.data, binary, sizeof(binary)) == 0);
    CHECK(memcmp((unsigned char *)bytes.data + 4, binary, sizeof(binary)) == 0);
    {
        const size_t used = arena.used;
        void *data = bytes.data;
        const size_t capacity = bytes.capacity;
        CHECK(used > capacity); /* Previous buffers remain reserved in the arena. */
        CHECK(litryn_vector_reserve(&bytes, sizeof(backing) + 1) == LITRYN_ERROR_OUT_OF_MEMORY);
        CHECK(arena.used == used && bytes.data == data && bytes.capacity == capacity);
        CHECK(bytes.length == 8 && memcmp(bytes.data, binary, sizeof(binary)) == 0);
        litryn_vector_destroy(&bytes);
        CHECK(arena.used == used);
    }
    litryn_arena_reset(&arena);
    CHECK(arena.used == 0);
    return true;
}

bool test_vector(void)
{
    CHECK(test_vector_growth());
    CHECK(test_vector_failures());
    CHECK(test_vector_push());
    CHECK(test_bytes_and_arena());
    return true;
}
