#ifndef LITRYN_TEST_H
#define LITRYN_TEST_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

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

typedef struct test_allocation
{
    void *memory;
    size_t size;
    size_t alignment;
} test_allocation;

typedef struct test_allocator_state
{
    /* Simultaneous old/candidate interaction owners add tracked allocations, and each holds its
     * names whole in held text. This is bookkeeping capacity, not an engine memory allowance. */
    test_allocation live[2048];
    /* Optional caller-owned zeroed bookkeeping for multi-owner tests. This does
     * not change any production allowance; it must outlive the allocator. */
    test_allocation *tracking;
    size_t tracking_capacity;
    size_t attempts;
    size_t allocations;
    size_t deallocations;
    size_t live_count;
    bool fail;
    size_t fail_on_attempt; /* Zero disables; otherwise fail this 1-based attempt. */
    bool metadata_error;
} test_allocator_state;

litryn_allocator test_allocator_make(test_allocator_state *state);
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
