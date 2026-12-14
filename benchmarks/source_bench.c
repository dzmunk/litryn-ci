#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "litryn/source.h"
#include "litryn/version.h"

static litryn_u32 random_next(litryn_u32 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static bool succeeded(litryn_result result)
{
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Benchmark failed: %s\n", litryn_result_string(result));
        return false;
    }
    return true;
}

static void report(const char *name, size_t operations, size_t length, clock_t start,
                   clock_t finish)
{
    if (start == (clock_t)-1 || finish == (clock_t)-1 || finish < start)
    {
        printf("%s: %zu operations, %zu bytes; CPU timer unavailable\n", name, operations, length);
    }
    else
    {
        const double seconds = ((double)finish - (double)start) / (double)CLOCKS_PER_SEC;
        printf("%-28s %6zu operations %9.6f CPU seconds %zu bytes\n", name, operations, seconds,
               length);
    }
}

static bool benchmark_edits(litryn_source *source, const char *name, unsigned int mode,
                            size_t operations)
{
    litryn_u32 random = UINT32_C(0x93a4752b);
    const clock_t start = clock();
    for (size_t i = 0; i < operations; ++i)
    {
        unsigned char bytes[4];
        const size_t length = litryn_source_length(source);
        litryn_source_edit edit = {length, 0, bytes, 1};
        for (size_t j = 0; j < sizeof(bytes); ++j)
        {
            bytes[j] = (unsigned char)random_next(&random);
        }
        if (mode == 1)
        {
            edit.start = length / 2;
        }
        else if (mode == 2)
        {
            size_t available;
            edit.start = (size_t)random_next(&random) % (length + 1);
            available = length - edit.start;
            edit.delete_length = (size_t)random_next(&random) % 4;
            if (edit.delete_length > available)
            {
                edit.delete_length = available;
            }
            edit.insert_length = (size_t)random_next(&random) % 4;
        }
        else if (mode == 3)
        {
            edit.start = (size_t)random_next(&random) % length;
            edit.delete_length = 1;
        }
        if (!succeeded(litryn_source_apply(source, litryn_source_revision(source), &edit, 1)))
        {
            return false;
        }
    }
    report(name, operations, litryn_source_length(source), start, clock());
    return true;
}

static bool small_scenario(const char *name, unsigned int mode)
{
    litryn_source *source = NULL;
    bool result;
    if (!succeeded(litryn_source_create(litryn_allocator_system(), NULL, 0, &source)))
    {
        return false;
    }
    result = benchmark_edits(source, name, mode, 5000);
    litryn_source_destroy(source);
    return result;
}

static litryn_result checksum_span(void *user, const unsigned char *bytes, size_t length)
{
    litryn_u64 *checksum = user;
    for (size_t i = 0; i < length; ++i)
    {
        *checksum += bytes[i];
    }
    return LITRYN_OK;
}

static bool large_scenario(void)
{
    const size_t length = (size_t)4 * 1024 * 1024;
    const size_t reads = 32;
    litryn_source *source = NULL;
    void *buffer = NULL;
    litryn_u64 checksum = 0;
    bool success = false;
    clock_t start;
    if (!succeeded(litryn_allocate(litryn_allocator_system(), length, 1, &buffer)))
    {
        return false;
    }
    memset(buffer, 'a', length);
    if (!succeeded(litryn_source_create(litryn_allocator_system(), buffer, length, &source)))
    {
        goto done;
    }
    if (!benchmark_edits(source, "4 MiB + small replacements", 3, 2000))
    {
        goto done;
    }
    start = clock();
    for (size_t i = 0; i < reads; ++i)
    {
        if (!succeeded(litryn_source_visit(source, litryn_source_revision(source), 0, length,
                                           checksum_span, &checksum)))
        {
            goto done;
        }
    }
    report("span traversal + checksum", reads, length, start, clock());
    start = clock();
    for (size_t i = 0; i < reads; ++i)
    {
        if (!succeeded(
                litryn_source_copy(source, litryn_source_revision(source), 0, length, buffer)))
        {
            goto done;
        }
    }
    report("flatten to caller storage", reads, length, start, clock());
    (void)checksum_span(&checksum, buffer, length);
    printf("Read checksum: %" PRIu64 "\n", checksum);
    success = true;

done:
    litryn_source_destroy(source);
    litryn_deallocate(litryn_allocator_system(), buffer, length, 1);
    return success;
}

int main(void)
{
    printf("Litryn %s source baseline (%s)\n", litryn_version_string(), litryn_build_compiler());
    return small_scenario("sequential typing", 0) && small_scenario("middle insertions", 1) &&
                   small_scenario("random small edits", 2) && large_scenario()
               ? 0
               : 1;
}
