#ifndef LITRYN_TEST_H
#define LITRYN_TEST_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "litryn/allocator.h"

/* Always active, including Release/NDEBUG builds. No test framework dependency. A failure ends the
 * process: returning a value would read as success from main and from an int helper. */
#define CHECK(expression) \
    do \
    { \
        if (!(expression)) \
        { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #expression); \
            exit(EXIT_FAILURE); \
        } \
    } while (0)

/* Whether the capacity and stress tests run at their sanitizer size (LITRYN_TEST_SIZE=reduced,
 * which a sanitizer tree's ctest sets): fewer repetitions and a smaller corpus that reach the same
 * lines and branches, every boundary still at its full magnitude (docs/VALIDATION.md "Sanitizer
 * sizes"). */
static inline bool test_size_reduced(void)
{
    const char *size = getenv("LITRYN_TEST_SIZE");
    return size && !strcmp(size, "reduced");
}

/* The part K/M of a test that ctest runs in M parts, as its command line has it: false unless K is
 * one of 1 to M. */
static inline bool test_part(const char *text, size_t *part, size_t *parts)
{
    char *end = NULL;
    *part = strtoul(text, &end, 10);
    *parts = *end == '/' ? strtoul(end + 1, &end, 10) : 0;
    return !*end && *part && *part <= *parts;
}

typedef struct test_allocation
{
    void *memory;
    size_t size;
    size_t alignment;
} test_allocation;

typedef struct test_allocator_state
{
    /* The live allocations, an open-addressed table of live_capacity records that doubles before
     * it is half full and is released when the last allocation is: bookkeeping of any size, not an
     * engine memory allowance. A state is not copied while it holds allocations. */
    test_allocation *live;
    size_t live_capacity;
    size_t attempts;
    size_t allocations;
    size_t deallocations;
    size_t live_count;
    size_t live_bytes;
    size_t largest; /* The largest allocation yet. */
    bool fail;
    size_t fail_on_attempt; /* Zero disables; otherwise fail this 1-based attempt. */
    bool unfilled;          /* Fresh memory as the system gives it: a cost is the engine's alone. */
    bool metadata_error;
} test_allocator_state;

litryn_allocator test_allocator_make(test_allocator_state *state);
/* The system allocator with every fresh byte set, to another value for `other`: two results made
 * from the same input through the two differ where one read memory nothing had written. Fresh
 * memory from test_allocator_make is set as from the first. */
litryn_allocator test_allocator_filled(bool other);
/* The bytes of the live allocations. */
size_t test_allocator_live_bytes(const test_allocator_state *state);
/* The size of live allocation `memory`; zero when it is not one. */
size_t test_allocator_size(const test_allocator_state *state, const void *memory);

/* An allocator that gives a freed block back to the next request of its size and alignment, the
 * one freed last first, as a system allocator's size classes may: what is made after another was
 * destroyed then has the destroyed one's address. It holds the last `room` blocks freed, in the
 * caller's `held`. */
typedef struct test_recycler
{
    litryn_allocator under;
    test_allocation *held;
    size_t room, count;
} test_recycler;

litryn_allocator test_recycler_make(test_recycler *recycler);
/* Gives the blocks it holds back to the allocator under it. */
void test_recycler_release(test_recycler *recycler);

bool test_allocator(void);
bool test_arena(void);
bool test_handle(void);
bool test_vector(void);
bool test_version(void);
bool test_source(void);
bool test_source_internal(void);
bool test_lexer(void);
bool test_parser(void);
bool test_incremental(void);
bool test_authored(void);
bool test_lowering(void);

#endif
