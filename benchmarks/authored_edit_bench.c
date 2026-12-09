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

typedef enum benchmark_operation
{
    BENCH_LITERAL,
    BENCH_SPLIT,
    BENCH_BREAK_START,
    BENCH_BREAK_MIDDLE,
    BENCH_BREAK_END,
    BENCH_JOIN,
    BENCH_STRONG_ON,
    BENCH_STRONG_OFF,
    BENCH_STRONG_NOOP
} benchmark_operation;

typedef union benchmark_request
{
    litryn_authored_text_edit_request literal;
    litryn_authored_paragraph_split_request split;
    litryn_authored_paragraph_break_request paragraph_break;
    litryn_authored_paragraph_join_request join;
    litryn_authored_inline_format_request strong;
} benchmark_request;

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

static bool find_paragraph(const litryn_authored_result *result, size_t position,
                           litryn_authored_handle *out)
{
    for (size_t i = 0; i < litryn_authored_result_node_count(result); ++i)
    {
        const litryn_authored_handle handle = {(litryn_u32)i};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, handle, &info) != LITRYN_OK ||
            info.kind != LITRYN_AUTHORED_PARAGRAPH)
        {
            continue;
        }
        for (size_t j = 0; j < info.origin_count; ++j)
        {
            litryn_authored_origin origin;
            if (litryn_authored_result_origin(result, handle, j, &origin) != LITRYN_OK)
            {
                return false;
            }
            if (origin.role == LITRYN_AUTHORED_ORIGIN_WHOLE && position >= origin.start &&
                position < origin.start + origin.length)
            {
                *out = handle;
                return true;
            }
        }
    }
    return false;
}

static litryn_result create_plan(benchmark_operation operation, litryn_allocator allocator,
                                 const benchmark_request *request,
                                 litryn_authored_text_edit_plan **out_plan,
                                 litryn_authored_edit_disposition *out_disposition,
                                 litryn_authored_edit_capability *out_capability,
                                 litryn_authored_edit_measurement *out_measurement)
{
    if (operation == BENCH_SPLIT)
    {
        return litryn_authored_paragraph_split_plan_create(
            allocator, &request->split, out_plan, out_disposition, out_capability, out_measurement);
    }
    if (operation >= BENCH_BREAK_START && operation <= BENCH_BREAK_END)
    {
        return litryn_authored_paragraph_break_plan_create(allocator, &request->paragraph_break,
                                                           out_plan, out_disposition,
                                                           out_capability, out_measurement);
    }
    if (operation == BENCH_JOIN)
    {
        return litryn_authored_paragraph_join_plan_create(
            allocator, &request->join, out_plan, out_disposition, out_capability, out_measurement);
    }
    if (operation >= BENCH_STRONG_ON)
    {
        return litryn_authored_strong_plan_create(allocator, &request->strong, out_plan,
                                                  out_disposition, out_capability, out_measurement);
    }
    return litryn_authored_text_edit_plan_create(allocator, &request->literal, out_plan,
                                                 out_disposition, out_capability, out_measurement);
}

static const char *operation_name(benchmark_operation operation)
{
    if (operation == BENCH_SPLIT)
    {
        return "split";
    }
    if (operation == BENCH_BREAK_START)
    {
        return "paragraph-break-start";
    }
    if (operation == BENCH_BREAK_MIDDLE)
    {
        return "paragraph-break-middle";
    }
    if (operation == BENCH_BREAK_END)
    {
        return "paragraph-break-end";
    }
    if (operation == BENCH_JOIN)
    {
        return "join";
    }
    if (operation == BENCH_STRONG_ON)
    {
        return "strong-on";
    }
    if (operation == BENCH_STRONG_OFF)
    {
        return "strong-off";
    }
    if (operation == BENCH_STRONG_NOOP)
    {
        return "strong-noop";
    }
    return "literal";
}

#define REQUIRE(expression) \
    do \
    { \
        if ((expression) != LITRYN_OK) \
            return false; \
    } while (0)

static bool run(benchmark_operation operation, size_t paragraphs)
{
    static const char plain_unit[] = "Paragraph text.\n\n";
    static const char strong_unit[] = "Paragraph \\strong{text}.\n\n";
    static const char replacement[] = "Litryn*";
    const bool initially_strong = operation == BENCH_STRONG_OFF || operation == BENCH_STRONG_NOOP;
    const char *unit = initially_strong ? strong_unit : plain_unit;
    const size_t width = initially_strong ? sizeof(strong_unit) - 1 : sizeof(plain_unit) - 1;
    if (paragraphs == 0 || paragraphs > SIZE_MAX / width ||
        (operation == BENCH_JOIN && paragraphs < 2))
    {
        return false;
    }
    const size_t length = paragraphs * width;
    char *bytes = malloc(length);
    if (bytes == NULL)
    {
        return false;
    }
    for (size_t i = 0; i < paragraphs; ++i)
    {
        memcpy(bytes + i * width, unit, width);
    }

    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *old_result = NULL;
    litryn_authored_result *new_result = NULL;
    litryn_authored_result *oracle = NULL;
    litryn_authored_sidecar *old_sidecar = NULL;
    litryn_authored_sidecar *new_sidecar = NULL;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_handle text;
    litryn_authored_handle paragraph;
    litryn_authored_handle right;
    litryn_authored_update_measurement update = {0};
    double profile_reprojection_ms = 0.0;
    struct timespec stamp[7];
    REQUIRE(litryn_source_create(allocator, bytes, length, &source));
    free(bytes);
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_update_initialize(allocator, source, syntax,
                                              (litryn_source_id){BENCH_SOURCE_ID}, &old_result,
                                              &old_sidecar, NULL));
    size_t target_index = paragraphs / 2;
    if (operation == BENCH_JOIN && target_index + 1 == paragraphs)
    {
        --target_index;
    }
    const size_t target_start = target_index * width;
    const size_t selection = target_start + (operation == BENCH_SPLIT          ? 9
                                             : operation == BENCH_BREAK_START  ? 0
                                             : operation == BENCH_BREAK_MIDDLE ? 4
                                             : operation == BENCH_BREAK_END    ? 15
                                             : initially_strong ? sizeof("Paragraph \\strong{") - 1
                                                                : 10);
    const size_t text_lookup = operation == BENCH_BREAK_END ? selection - 1 : selection;
    if (!find_text(old_result, text_lookup, &text) ||
        !find_paragraph(old_result, target_start, &paragraph) ||
        (operation == BENCH_JOIN && !find_paragraph(old_result, target_start + width, &right)))
    {
        return false;
    }
    benchmark_request request;
    if (operation == BENCH_SPLIT)
    {
        request.split = (litryn_authored_paragraph_split_request){
            source,
            syntax,
            old_result,
            {BENCH_SOURCE_ID},
            1,
            length,
            paragraph,
            text,
            {selection, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
            LITRYN_AUTHORED_EDIT_LINE_LF};
    }
    else if (operation >= BENCH_BREAK_START && operation <= BENCH_BREAK_END)
    {
        const litryn_authored_edit_affinity affinity = operation == BENCH_BREAK_END
                                                           ? LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS
                                                           : LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        request.paragraph_break =
            (litryn_authored_paragraph_break_request){source,
                                                      syntax,
                                                      old_result,
                                                      {BENCH_SOURCE_ID},
                                                      1,
                                                      length,
                                                      paragraph,
                                                      text,
                                                      {selection, 0, affinity, affinity},
                                                      LITRYN_AUTHORED_EDIT_LINE_LF};
    }
    else if (operation == BENCH_JOIN)
    {
        request.join =
            (litryn_authored_paragraph_join_request){source,
                                                     syntax,
                                                     old_result,
                                                     {BENCH_SOURCE_ID},
                                                     1,
                                                     length,
                                                     paragraph,
                                                     right,
                                                     LITRYN_AUTHORED_EDIT_JOIN_ONE_ASCII_SPACE};
    }
    else if (operation >= BENCH_STRONG_ON)
    {
        request.strong = (litryn_authored_inline_format_request){
            source,
            syntax,
            old_result,
            {BENCH_SOURCE_ID},
            1,
            length,
            text,
            {selection, 4, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
            operation == BENCH_STRONG_OFF ? LITRYN_AUTHORED_EDIT_WRAPPER_OFF
                                          : LITRYN_AUTHORED_EDIT_WRAPPER_ON};
    }
    else
    {
        request.literal = (litryn_authored_text_edit_request){
            source,
            syntax,
            old_result,
            {BENCH_SOURCE_ID},
            1,
            length,
            LITRYN_AUTHORED_EDIT_TEXT,
            text,
            {selection, 4, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
            replacement,
            sizeof(replacement) - 1,
            LITRYN_AUTHORED_EDIT_LINE_LF,
            NULL,
            {0}};
    }

    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement planning = {0};
    REQUIRE(
        create_plan(operation, allocator, &request, &plan, &disposition, &capability, &planning));
    const litryn_authored_edit_disposition expected_disposition =
        operation == BENCH_STRONG_NOOP ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED;
    if (plan == NULL || disposition != expected_disposition ||
        capability != LITRYN_AUTHORED_EDIT_CAPABLE)
    {
        return false;
    }
    litryn_authored_text_edit_plan_destroy(plan);
    plan = NULL;
    double samples[SAMPLE_COUNT];
    for (size_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        if (!time_now(&stamp[0]))
        {
            return false;
        }
        REQUIRE(create_plan(operation, allocator, &request, &plan, &disposition, &capability,
                            &planning));
        if (!time_now(&stamp[1]))
        {
            return false;
        }
        samples[i] = elapsed_ms(stamp[0], stamp[1]);
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
    }
    qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), compare_double);

    if (operation == BENCH_STRONG_NOOP)
    {
        printf("operation=%s paragraphs=%zu source_bytes=%zu plan_ms median=%.6f "
               "spread=[%.6f,%.6f]\n",
               operation_name(operation), paragraphs, length, samples[SAMPLE_COUNT / 2], samples[0],
               samples[SAMPLE_COUNT - 1]);
        printf("  planner fragments=%zu authored_records=%zu context_bytes=%zu syntax_records=%zu "
               "source_copies=%zu compared_bytes=%zu edits=%zu insert_bytes=%zu allocations=%zu "
               "allocated_bytes=%zu\n",
               planning.text_fragments_inspected, planning.authored_records_inspected,
               planning.context_bytes_inspected, planning.syntax_records_inspected,
               planning.source_bytes_copied, planning.source_bytes_compared,
               planning.emitted_edit_count, planning.emitted_insert_bytes,
               planning.allocation_calls, planning.allocated_bytes);
        litryn_authored_sidecar_destroy(old_sidecar);
        litryn_authored_result_destroy(old_result);
        litryn_syntax_tree_destroy(syntax);
        litryn_token_stream_destroy(tokens);
        litryn_source_destroy(source);
        return counter.live_bytes == 0 && counter.calls == counter.releases;
    }

    REQUIRE(
        create_plan(operation, allocator, &request, &plan, &disposition, &capability, &planning));
    litryn_text_transition transition;
    REQUIRE(litryn_authored_text_edit_plan_transition(plan, &transition));
    const size_t operation_live = counter.live_bytes;
    counter.peak_bytes = operation_live;
    bool changed = false;
    if (!time_now(&stamp[0]))
    {
        return false;
    }
    REQUIRE(litryn_authored_text_edit_plan_apply(plan, source, &changed));
    if (!changed || !time_now(&stamp[1]))
    {
        return false;
    }
    REQUIRE(litryn_token_stream_update(tokens, source, &transition));
    if (!time_now(&stamp[2]))
    {
        return false;
    }
    REQUIRE(litryn_syntax_tree_update_evidenced(syntax, source, tokens, &transition, &evidence));
    if (!time_now(&stamp[3]))
    {
        return false;
    }
    REQUIRE(litryn_authored_update(old_result, old_sidecar, source, syntax,
                                   (litryn_source_id){BENCH_SOURCE_ID}, &transition, evidence,
                                   &new_result, &new_sidecar, &update));
    if (!time_now(&stamp[4]))
    {
        return false;
    }
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(old_sidecar);
    litryn_authored_result_destroy(old_result);
    litryn_authored_text_edit_plan_destroy(plan);
    if (!time_now(&stamp[5]))
    {
        return false;
    }
    const size_t update_peak = counter.peak_bytes;

    REQUIRE(litryn_authored_lower_full(allocator, source, syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &oracle));
    bool equal = false;
    REQUIRE(litryn_authored_result_equal(new_result, oracle, &equal));
    if (!equal || litryn_authored_result_check(new_result) != LITRYN_OK)
    {
        return false;
    }
    if (!time_now(&stamp[6]))
    {
        return false;
    }
    if (operation >= BENCH_BREAK_START && operation <= BENCH_BREAK_END)
    {
        const size_t projection_position = target_start + (operation == BENCH_BREAK_START ? 13 : 0);
        litryn_authored_handle projection_root;
        litryn_authored_profile_projection *projection = NULL;
        struct timespec start;
        struct timespec end;
        if (!find_paragraph(new_result, projection_position, &projection_root) || !time_now(&start))
        {
            return false;
        }
        const litryn_authored_profile_request profile_request = {.source = source,
                                                                 .syntax = syntax,
                                                                 .result = new_result,
                                                                 .source_id = {BENCH_SOURCE_ID},
                                                                 .expected_revision = 2,
                                                                 .expected_length =
                                                                     litryn_source_length(source),
                                                                 .root = projection_root};
        REQUIRE(litryn_authored_profile_project(allocator, &profile_request, &projection));
        if (!time_now(&end) ||
            litryn_authored_profile_projection_disposition(projection) !=
                LITRYN_AUTHORED_PROFILE_VALID ||
            litryn_authored_profile_projection_block_count(projection) != 1)
        {
            return false;
        }
        profile_reprojection_ms = elapsed_ms(start, end);
        litryn_authored_profile_projection_destroy(projection);
    }

    printf("operation=%s paragraphs=%zu source_bytes=%zu plan_ms median=%.6f spread=[%.6f,%.6f] "
           "commit=%.6f lexer=%.6f parser=%.6f authored=%.6f cleanup=%.6f total=%.6f\n",
           operation_name(operation), paragraphs, length, samples[SAMPLE_COUNT / 2], samples[0],
           samples[SAMPLE_COUNT - 1], elapsed_ms(stamp[0], stamp[1]),
           elapsed_ms(stamp[1], stamp[2]), elapsed_ms(stamp[2], stamp[3]),
           elapsed_ms(stamp[3], stamp[4]), elapsed_ms(stamp[4], stamp[5]),
           elapsed_ms(stamp[0], stamp[5]));
    printf("  planner fragments=%zu authored_records=%zu context_bytes=%zu syntax_records=%zu "
           "replacement_bytes=%zu "
           "source_copies=%zu compared_bytes=%zu edits=%zu insert_bytes=%zu allocations=%zu "
           "allocated_bytes=%zu "
           "break_route=%d\n",
           planning.text_fragments_inspected, planning.authored_records_inspected,
           planning.context_bytes_inspected, planning.syntax_records_inspected,
           planning.replacement_bytes_inspected, planning.source_bytes_copied,
           planning.source_bytes_compared, planning.emitted_edit_count,
           planning.emitted_insert_bytes, planning.allocation_calls, planning.allocated_bytes,
           (int)planning.paragraph_break_route);
    printf("  update reason=%d lex_bytes=%zu parser_bytes=%zu owners=%zu cached_syntax=%zu "
           "semantic_records=%zu shared_pages=%zu whole_allocator_live=%zu peak=%zu extra_peak=%zu "
           "profile_reprojection_ms=%.6f oracle_and_audit_ms=%.6f\n",
           (int)update.reason, tokens->stats.bytes, syntax->stats.bytes, update.owner_queries,
           update.lowering.syntax_metadata_records_visited,
           update.lowering.semantic_records_produced, update.storage.semantic_pages_shared,
           operation_live, update_peak, update_peak - operation_live, profile_reprojection_ms,
           elapsed_ms(stamp[5], stamp[6]));

    litryn_authored_result_destroy(oracle);
    litryn_authored_sidecar_destroy(new_sidecar);
    litryn_authored_result_destroy(new_result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return update.reason == LITRYN_AUTHORED_UPDATE_LOCAL && update.full_lower_calls == 0 &&
           counter.live_bytes == 0 && counter.calls == counter.releases;
}

static bool run_owner_planning(size_t text_bytes)
{
    if (text_bytes < 2 || text_bytes == SIZE_MAX)
    {
        return false;
    }
    char *bytes = malloc(text_bytes + 1);
    if (bytes == NULL)
    {
        return false;
    }
    memset(bytes, 'a', text_bytes);
    bytes[text_bytes] = '\n';
    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_handle text;
    litryn_authored_handle paragraph;
    REQUIRE(litryn_source_create(allocator, bytes, text_bytes + 1, &source));
    free(bytes);
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_update_initialize(
        allocator, source, syntax, (litryn_source_id){BENCH_SOURCE_ID}, &result, &sidecar, NULL));
    if (!find_text(result, text_bytes / 2, &text) || !find_paragraph(result, 0, &paragraph))
    {
        return false;
    }
    const litryn_authored_paragraph_split_request request = {
        source,
        syntax,
        result,
        {BENCH_SOURCE_ID},
        1,
        text_bytes + 1,
        paragraph,
        text,
        {text_bytes / 2, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        LITRYN_AUTHORED_EDIT_LINE_LF};
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement planning = {0};
    double samples[SAMPLE_COUNT];
    for (size_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        struct timespec start;
        struct timespec end;
        if (!time_now(&start))
        {
            return false;
        }
        REQUIRE(litryn_authored_paragraph_split_plan_create(allocator, &request, &plan,
                                                            &disposition, &capability, &planning));
        if (!time_now(&end) || plan == NULL || disposition != LITRYN_AUTHORED_EDIT_PREPARED ||
            capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return false;
        }
        samples[i] = elapsed_ms(start, end);
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
    }
    qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), compare_double);
    printf("operation=split-owner text_bytes=%zu plan_ms median=%.6f spread=[%.6f,%.6f] "
           "fragments=%zu authored_records=%zu context_bytes=%zu syntax_records=%zu "
           "source_copies=%zu compared_bytes=%zu allocations=%zu allocated_bytes=%zu\n",
           text_bytes, samples[SAMPLE_COUNT / 2], samples[0], samples[SAMPLE_COUNT - 1],
           planning.text_fragments_inspected, planning.authored_records_inspected,
           planning.context_bytes_inspected, planning.syntax_records_inspected,
           planning.source_bytes_copied, planning.source_bytes_compared, planning.allocation_calls,
           planning.allocated_bytes);
    const litryn_authored_paragraph_break_request break_request = {
        source,
        syntax,
        result,
        {BENCH_SOURCE_ID},
        1,
        text_bytes + 1,
        paragraph,
        text,
        {text_bytes / 2, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT},
        LITRYN_AUTHORED_EDIT_LINE_LF};
    planning = (litryn_authored_edit_measurement){0};
    for (size_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        struct timespec start;
        struct timespec end;
        if (!time_now(&start))
        {
            return false;
        }
        REQUIRE(litryn_authored_paragraph_break_plan_create(allocator, &break_request, &plan,
                                                            &disposition, &capability, &planning));
        if (!time_now(&end) || plan == NULL || disposition != LITRYN_AUTHORED_EDIT_PREPARED ||
            capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return false;
        }
        samples[i] = elapsed_ms(start, end);
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
    }
    qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), compare_double);
    printf("operation=paragraph-break-owner text_bytes=%zu plan_ms median=%.6f "
           "spread=[%.6f,%.6f] fragments=%zu authored_records=%zu context_bytes=%zu "
           "syntax_records=%zu source_copies=%zu compared_bytes=%zu allocations=%zu "
           "allocated_bytes=%zu\n",
           text_bytes, samples[SAMPLE_COUNT / 2], samples[0], samples[SAMPLE_COUNT - 1],
           planning.text_fragments_inspected, planning.authored_records_inspected,
           planning.context_bytes_inspected, planning.syntax_records_inspected,
           planning.source_bytes_copied, planning.source_bytes_compared, planning.allocation_calls,
           planning.allocated_bytes);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return counter.live_bytes == 0 && counter.calls == counter.releases;
}

static bool run_strong_planning(size_t paragraph_bytes, size_t word_bytes)
{
    if (word_bytes == 0 || paragraph_bytes < word_bytes + 2 || paragraph_bytes == SIZE_MAX)
    {
        return false;
    }
    const size_t prefix = (paragraph_bytes - word_bytes - 2) / 2;
    const size_t suffix = paragraph_bytes - prefix - word_bytes - 2;
    char *bytes = malloc(paragraph_bytes + 1);
    if (bytes == NULL)
    {
        return false;
    }
    memset(bytes, 'a', prefix);
    bytes[prefix] = ' ';
    memset(bytes + prefix + 1, 'w', word_bytes);
    bytes[prefix + word_bytes + 1] = ' ';
    memset(bytes + prefix + word_bytes + 2, 'z', suffix);
    bytes[paragraph_bytes] = '\n';
    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_handle text;
    REQUIRE(litryn_source_create(allocator, bytes, paragraph_bytes + 1, &source));
    free(bytes);
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_update_initialize(
        allocator, source, syntax, (litryn_source_id){BENCH_SOURCE_ID}, &result, &sidecar, NULL));
    if (!find_text(result, prefix + 1, &text))
    {
        return false;
    }
    const litryn_authored_inline_format_request request = {source,
                                                           syntax,
                                                           result,
                                                           {BENCH_SOURCE_ID},
                                                           1,
                                                           paragraph_bytes + 1,
                                                           text,
                                                           {prefix + 1, word_bytes,
                                                            LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                                            LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
                                                           LITRYN_AUTHORED_EDIT_WRAPPER_ON};
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement planning = {0};
    double samples[SAMPLE_COUNT];
    for (size_t i = 0; i < SAMPLE_COUNT; ++i)
    {
        struct timespec start;
        struct timespec end;
        if (!time_now(&start))
        {
            return false;
        }
        REQUIRE(litryn_authored_strong_plan_create(allocator, &request, &plan, &disposition,
                                                   &capability, &planning));
        if (!time_now(&end) || plan == NULL || disposition != LITRYN_AUTHORED_EDIT_PREPARED ||
            capability != LITRYN_AUTHORED_EDIT_CAPABLE)
        {
            return false;
        }
        samples[i] = elapsed_ms(start, end);
        litryn_authored_text_edit_plan_destroy(plan);
        plan = NULL;
    }
    qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), compare_double);
    printf("operation=strong-owner paragraph_bytes=%zu word_bytes=%zu plan_ms median=%.6f "
           "spread=[%.6f,%.6f] fragments=%zu authored_records=%zu context_bytes=%zu "
           "syntax_records=%zu source_copies=%zu compared_bytes=%zu edits=%zu insert_bytes=%zu "
           "allocations=%zu "
           "allocated_bytes=%zu\n",
           paragraph_bytes, word_bytes, samples[SAMPLE_COUNT / 2], samples[0],
           samples[SAMPLE_COUNT - 1], planning.text_fragments_inspected,
           planning.authored_records_inspected, planning.context_bytes_inspected,
           planning.syntax_records_inspected, planning.source_bytes_copied,
           planning.source_bytes_compared, planning.emitted_edit_count,
           planning.emitted_insert_bytes, planning.allocation_calls, planning.allocated_bytes);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return counter.live_bytes == 0 && counter.calls == counter.releases;
}

#include "edit_comparison.h"
#include "wrapper_publication.h"

int main(int argc, char **argv)
{
    printf("Litryn authored editing planning: timespec_get(TIME_UTC) wall clock; not guaranteed "
           "monotonic. Selection lookup, setup, independent oracle, and exhaustive audit are "
           "outside the production update interval.\n");
    if ((argc == 2 || argc == 3) && strcmp(argv[1], "--wrapper-publication") == 0)
        return wrapper_publication_matrix(argc == 3 && strcmp(argv[2], "--smoke") == 0)
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    if ((argc == 2 || (argc == 3 && strcmp(argv[2], "--smoke") == 0)) &&
        strcmp(argv[1], "--comparison-planning") == 0)
        return edit_comparison_matrix(argc == 3) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2 && strcmp(argv[1], "--wrapper-domains") == 0)
        return wrapper_domain_matrix() ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc == 2)
    {
        char *end = NULL;
        const unsigned long value = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || value == 0 || value > 100000)
        {
            return EXIT_FAILURE;
        }
        for (benchmark_operation operation = BENCH_LITERAL; operation <= BENCH_STRONG_NOOP;
             ++operation)
        {
            if (!run(operation, (size_t)value))
            {
                return EXIT_FAILURE;
            }
        }

        return EXIT_SUCCESS;
    }
    if (argc != 1)
    {
        return EXIT_FAILURE;
    }
    const size_t sizes[] = {1000, 8000, 32000};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
    {
        for (benchmark_operation operation = BENCH_LITERAL; operation <= BENCH_STRONG_NOOP;
             ++operation)
        {
            if (!run(operation, sizes[i]))
            {
                return EXIT_FAILURE;
            }
        }
    }
    const size_t owner_sizes[] = {32, 4096, 65536};
    for (size_t i = 0; i < sizeof(owner_sizes) / sizeof(owner_sizes[0]); ++i)
    {
        if (!run_owner_planning(owner_sizes[i]))
        {
            return EXIT_FAILURE;
        }
    }
    const size_t paragraph_sizes[] = {32, 4096, 65536};
    for (size_t i = 0; i < sizeof(paragraph_sizes) / sizeof(paragraph_sizes[0]); ++i)
    {
        if (!run_strong_planning(paragraph_sizes[i], 4))
        {
            return EXIT_FAILURE;
        }
    }
    const size_t word_sizes[] = {4, 1024, 16384};
    for (size_t i = 0; i < sizeof(word_sizes) / sizeof(word_sizes[0]); ++i)
    {
        if (!run_strong_planning(word_sizes[i] + 30, word_sizes[i]))
        {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
