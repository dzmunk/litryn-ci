#include "authored_check.h"
#include "authored_update.h"
#include "syntax_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "authored_edit.h"
#include "authored_profile.h"

#define BENCH_SOURCE_ID UINT64_C(1011)
#define SAMPLE_COUNT 9u

typedef struct counting_allocator
{
    size_t calls, releases, live_bytes, peak_bytes;
} counting_allocator;

static void *count_allocate(void *user, size_t size, size_t alignment)
{
    counting_allocator *counter = user;
    void *memory = NULL;
    if (size > SIZE_MAX - counter->live_bytes ||
        litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    ++counter->calls;
    counter->live_bytes += size;
    if (counter->live_bytes > counter->peak_bytes)
    {
        counter->peak_bytes = counter->live_bytes;
    }
    return memory;
}

static void count_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    counting_allocator *counter = user;
    if (memory == NULL)
    {
        return;
    }
    ++counter->releases;
    counter->live_bytes -= size;
    litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
}

static litryn_allocator make_allocator(counting_allocator *counter)
{
    const litryn_allocator allocator = {counter, count_allocate, count_deallocate};
    return allocator;
}

static bool time_now(struct timespec *out)
{
    return timespec_get(out, TIME_UTC) == TIME_UTC;
}

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static int compare_double(const void *left, const void *right)
{
    const double a = *(const double *)left;
    const double b = *(const double *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

static bool find_text(const litryn_authored_result *result, size_t position,
                      litryn_authored_handle *out)
{
    for (size_t i = 0; i < litryn_authored_result_node_count(result); ++i)
    {
        const litryn_authored_handle handle = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, handle, &info) != LITRYN_OK ||
            info.kind != LITRYN_AUTHORED_TEXT)
        {
            continue;
        }
        size_t count;
        if (litryn_authored_result_text_fragment_count(result, handle, &count) != LITRYN_OK)
        {
            return false;
        }
        for (size_t j = 0; j < count; ++j)
        {
            litryn_authored_text_fragment fragment;
            if (litryn_authored_result_text_fragment(result, handle, j, &fragment) != LITRYN_OK)
            {
                return false;
            }
            if (position >= fragment.origin.start &&
                position < fragment.origin.start + fragment.origin.length)
            {
                *out = handle;
                return true;
            }
        }
    }
    return false;
}

#define REQUIRE(expression) \
    do \
    { \
        if ((expression) != LITRYN_OK) \
            return false; \
    } while (0)

#include "edit_comparison.h"

int main(int argc, char **argv)
{
    printf("Litryn authored editing planning: timespec_get(TIME_UTC) wall clock; not guaranteed "
           "monotonic. Setup and the independent oracle are outside the timed planning.\n");
    if ((argc == 2 || (argc == 3 && strcmp(argv[2], "--smoke") == 0)) &&
        strcmp(argv[1], "--comparison-planning") == 0)
        return edit_comparison_matrix(argc == 3) ? EXIT_SUCCESS : EXIT_FAILURE;
    return EXIT_FAILURE;
}
