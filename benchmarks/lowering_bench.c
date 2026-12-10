#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "authored_internal.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "litryn/version.h"

typedef struct counting_allocator
{
    size_t calls;
    size_t releases;
    size_t live_bytes;
    size_t peak_bytes;
} counting_allocator;

static void *count_allocate(void *user, size_t size, size_t alignment)
{
    counting_allocator *counter = (counting_allocator *)user;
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
    counting_allocator *counter = (counting_allocator *)user;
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

static bool succeeded(litryn_result result)
{
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Benchmark failed: %s\n", litryn_result_string(result));
        return false;
    }
    return true;
}

static bool make_repeated(const char *unit, size_t repetitions, unsigned char **out_bytes,
                          size_t *out_length)
{
    const size_t unit_length = strlen(unit);
    unsigned char *bytes;
    size_t length;
    if (unit_length == 0 || repetitions > SIZE_MAX / unit_length)
    {
        return false;
    }
    length = unit_length * repetitions;
    if (!succeeded(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes)))
    {
        return false;
    }
    for (size_t index = 0; index < repetitions; ++index)
    {
        memcpy(bytes + index * unit_length, unit, unit_length);
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static litryn_u64 authored_checksum(const litryn_authored_result *result)
{
    litryn_u64 checksum = 0;
    for (size_t index = 0; index < litryn_authored_result_node_count(result); ++index)
    {
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, (litryn_authored_handle){(litryn_u32)index},
                                        &info) != LITRYN_OK)
        {
            return UINT64_MAX;
        }
        checksum += (litryn_u64)info.kind + info.child_count + info.entry_count +
                    info.reference_count + info.origin_count + info.issue_count;
    }
    return checksum;
}

static double elapsed_milliseconds(struct timespec start, struct timespec finish)
{
    const double seconds = (double)(finish.tv_sec - start.tv_sec);
    const double nanoseconds = (double)(finish.tv_nsec - start.tv_nsec);
    return seconds * 1000.0 + nanoseconds / 1000000.0;
}

static bool get_time(struct timespec *out_time)
{
    return timespec_get(out_time, TIME_UTC) == TIME_UTC;
}

static bool multiply_count(size_t value, size_t scale, size_t *out_value)
{
    if (value != 0 && scale > SIZE_MAX / value)
    {
        return false;
    }
    *out_value = value * scale;
    return true;
}

static bool run_case(const char *name, const char *unit, size_t repetitions, size_t iterations)
{
    const litryn_allocator system = litryn_allocator_system();
    counting_allocator counter = {0};
    unsigned char *bytes = NULL;
    size_t length = 0;
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *authored = NULL;
    litryn_authored_lower_measurement measurement;
    litryn_authored_measurement authored_measurement = {0};
    double lowering_ms = 0.0;
    double query_ms = 0.0;
    double destruction_ms = 0.0;
    double lifecycle_ms = 0.0;
    size_t published_bytes = 0;
    size_t temporary_peak_bytes;
    litryn_u64 checksum = 0;
    bool success = false;
    if (!make_repeated(unit, repetitions, &bytes, &length) ||
        !succeeded(litryn_source_create(system, bytes, length, &source)) ||
        !succeeded(litryn_token_stream_create(system, &tokens)) ||
        !succeeded(litryn_syntax_tree_create(system, &syntax)) ||
        !succeeded(litryn_token_stream_lex(tokens, source, litryn_source_revision(source))) ||
        !succeeded(
            litryn_syntax_tree_parse(syntax, source, tokens, litryn_source_revision(source))))
    {
        goto done;
    }
    for (size_t iteration = 0; iteration < iterations; ++iteration)
    {
        struct timespec lifecycle_start;
        struct timespec lower_finish;
        struct timespec query_finish;
        struct timespec destroy_finish;
        if (!get_time(&lifecycle_start))
        {
            goto done;
        }
        if (!succeeded(litryn_authored_lower_full_measured(make_allocator(&counter), source, syntax,
                                                           (litryn_source_id){1}, &measurement,
                                                           &authored)))
        {
            goto done;
        }
        if (!get_time(&lower_finish))
        {
            goto done;
        }
        if (iteration == 0)
        {
            published_bytes = counter.live_bytes;
        }
        else if (published_bytes != counter.live_bytes)
        {
            fprintf(stderr, "Published allocation changed between identical runs in %s\n", name);
            goto done;
        }
        authored_measurement = litryn_authored_measure(authored);
        checksum += authored_checksum(authored);
        if (!get_time(&query_finish))
        {
            goto done;
        }
        litryn_authored_result_destroy(authored);
        authored = NULL;
        if (!get_time(&destroy_finish))
        {
            goto done;
        }
        lowering_ms += elapsed_milliseconds(lifecycle_start, lower_finish);
        query_ms += elapsed_milliseconds(lower_finish, query_finish);
        destruction_ms += elapsed_milliseconds(query_finish, destroy_finish);
        lifecycle_ms += elapsed_milliseconds(lifecycle_start, destroy_finish);
    }
    temporary_peak_bytes =
        counter.peak_bytes >= published_bytes ? counter.peak_bytes - published_bytes : 0;
    printf("%-18s bytes=%zu iterations=%zu lower_ms=%.3f query_ms=%.3f destroy_ms=%.3f "
           "lifecycle_ms=%.3f syntax_nodes=%zu diagnostics=%zu cst_metadata=%zu "
           "cst_relations=%zu seeks=%zu spelling_bytes=%zu semantic_records=%zu "
           "nodes=%zu fragments=%zu origins=%zu logical_payload=%zu "
           "published_bytes=%zu peak_temporary_excess_bytes=%zu peak_live_bytes=%zu "
           "alloc_calls_total=%zu alloc_calls_avg=%.1f "
           "publication_records=%zu publication_bytes=%zu "
           "validation_records=%zu validation_relations=%zu blocks=%zu checksum=%" PRIu64 "\n",
           name, length, iterations, lowering_ms / (double)iterations,
           query_ms / (double)iterations, destruction_ms / (double)iterations,
           lifecycle_ms / (double)iterations, measurement.syntax_nodes,
           measurement.syntax_diagnostics, measurement.syntax_metadata_records_visited,
           measurement.syntax_relations_visited, measurement.source_seeks,
           measurement.source_bytes_inspected, measurement.semantic_records_produced,
           authored_measurement.nodes,
           authored_measurement.text_fragments + authored_measurement.string_fragments,
           authored_measurement.origins, measurement.minimum_payload_bytes, published_bytes,
           temporary_peak_bytes, counter.peak_bytes, counter.calls,
           (double)counter.calls / (double)iterations, measurement.publication_records_copied,
           measurement.publication_bytes_copied, measurement.validation_records_visited,
           measurement.validation_relations_visited, measurement.published_blocks, checksum);
    success = true;
done:
    litryn_authored_result_destroy(authored);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    litryn_deallocate(system, bytes, length, 1);
    if (counter.live_bytes != 0 || counter.calls != counter.releases)
    {
        fprintf(stderr, "Benchmark allocator leak in %s\n", name);
        success = false;
    }
    return success;
}

int main(int argc, char **argv)
{
    size_t scale = 1;
    size_t repetitions;
    char definition_name[48];
    static const size_t definition_sizes[] = {1000, 2000, 4000, 8000};
    if (argc > 2)
    {
        fprintf(stderr, "usage: %s [scale]\n", argv[0]);
        return 2;
    }
    if (argc == 2)
    {
        char *end = NULL;
        uintmax_t parsed;
        errno = 0;
        parsed = strtoumax(argv[1], &end, 10);
        if (errno != 0 || end == argv[1] || *end != '\0' || parsed == 0 || parsed > SIZE_MAX)
        {
            fprintf(stderr, "invalid benchmark scale: %s\n", argv[1]);
            return 2;
        }
        scale = (size_t)parsed;
    }
    printf("Litryn %s full authored lowering\n", litryn_version_string());
    printf("Timing uses C17 timespec_get(TIME_UTC), a wall-clock source that may be adjusted; "
           "values are neither guaranteed monotonic nor CPU time.\n");
    if (!multiply_count(65536, scale, &repetitions) ||
        !run_case("plain", "aaaaaaaaaaaaaaaa", repetitions, 20) ||
        !multiply_count(32768, scale, &repetitions) ||
        !run_case("paragraphs", "Paragraph text.\n\n", repetitions, 3) ||
        !multiply_count(4096, scale, &repetitions) ||
        !run_case("inline-heavy", "Text \\emph{em} \\strong{strong} plain \\x(v: 1){body}\n",
                  repetitions, 3) ||
        !run_case("malformed", "\\figure(width: , caption: {Still here})\n", repetitions, 3))
    {
        return 1;
    }
    for (size_t index = 0; index < sizeof(definition_sizes) / sizeof(definition_sizes[0]); ++index)
    {
        int written;
        if (!multiply_count(definition_sizes[index], scale, &repetitions))
        {
            return 1;
        }
        written =
            snprintf(definition_name, sizeof(definition_name), "definition-units-%zu", repetitions);
        if (written < 0 || (size_t)written >= sizeof(definition_name) ||
            !run_case(
                definition_name,
                "\\tokens(body: 12pt)\n\\format(font-weight: 700){Local}\n\\lua{function half(x) "
                "return x "
                "/ 2 end}\n",
                repetitions, 1))
        {
            return 1;
        }
    }
    return 0;
}
