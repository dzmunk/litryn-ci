/* Literal-planner equality workload. Uses the benchmark's allocator/timer;
 * source fragmentation, frontend construction and expected edits are setup. */
#ifndef LITRYN_EDIT_COMPARISON_BENCH_H
#define LITRYN_EDIT_COMPARISON_BENCH_H

#include "editor_caret.h"
#include "source_metrics.h"
#include "test.h"

/* Untimed independent reconstruction: plans may outlive every construction
 * frontend. Expected source/display/origins come from fixture literals, never
 * from a plan's returned edit. This also exercises the actual current caret map. */
static bool verify_comparison_transaction(litryn_allocator allocator, const char *before,
                                          size_t before_length, size_t start, size_t removed,
                                          const char *payload, size_t payload_length,
                                          const char *expected, size_t expected_length,
                                          const char *display, size_t display_length,
                                          size_t explicit_start, size_t post_position,
                                          litryn_authored_edit_affinity affinity, bool noop)
{
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *result = NULL;
    litryn_authored_text_edit_plan *plan = NULL;
    REQUIRE(litryn_source_create(allocator, before, before_length, &source));
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_lower_full(allocator, source, syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &result));
    litryn_authored_handle text;
    CHECK(find_text(result, start, &text));
    const litryn_authored_text_edit_request request = {
        .source = source,
        .syntax = syntax,
        .result = result,
        .source_id = {BENCH_SOURCE_ID},
        .expected_revision = 1,
        .expected_length = before_length,
        .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
        .target = text,
        .selection = {start, removed, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      removed == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                   : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        .replacement = payload,
        .replacement_length = payload_length};
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    REQUIRE(litryn_authored_text_edit_plan_create(allocator, &request, &plan, &disposition,
                                                  &capability, NULL));
    CHECK(disposition == (noop ? LITRYN_AUTHORED_EDIT_NOOP : LITRYN_AUTHORED_EDIT_PREPARED));
    CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    if (payload_length == 0 && explicit_start == SIZE_MAX)
    {
        /* Genuine unshielded deletion remains a zero-payload source edit. */
        const litryn_authored_edit_measurement work =
            litryn_authored_text_edit_plan_measurement(plan);
        CHECK(work.source_bytes_compared == 0 && work.emitted_insert_bytes == 0);
        /* With the byte before the edit, read by the `\\-` and comment checks, and the byte after
         * it, which may not be a `{` a retained `^` or `_` would join. */
        CHECK(work.source_bytes_copied ==
              before_length + 1 + (start + removed < before_length ? 1u : 0u));
        CHECK(work.context_bytes_inspected == before_length + 3);
        CHECK(work.replacement_bytes_inspected == 0 && work.allocation_calls == 4);
        litryn_source_edit edit;
        REQUIRE(litryn_authored_text_edit_plan_edit(plan, 0, &edit));
        CHECK(edit.start == start && edit.delete_length == removed && edit.insert_length == 0);
    }
    litryn_authored_edit_post_selection post;
    REQUIRE(litryn_authored_text_edit_plan_post_selection(plan, &post));
    CHECK(post.start == post_position && post.length == 0);
    CHECK(post.start_affinity == affinity && post.end_affinity == affinity);
    CHECK(post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT && post.source_id.value == BENCH_SOURCE_ID);
    CHECK(post.revision == (noop ? 1u : 2u));
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    result = NULL;
    syntax = NULL;
    tokens = NULL;
    REQUIRE(litryn_source_compact(source, 1));
    bool changed = false;
    REQUIRE(litryn_authored_text_edit_plan_apply(plan, source, &changed));
    CHECK(changed == !noop);
    CHECK(litryn_source_revision(source) == post.revision);
    CHECK(litryn_source_length(source) == expected_length);
    unsigned char *actual = malloc(expected_length);
    CHECK(actual != NULL);
    REQUIRE(litryn_source_copy(source, post.revision, 0, expected_length, actual));
    CHECK(memcmp(actual, expected, expected_length) == 0);
    litryn_authored_text_edit_plan_destroy(plan);

    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, post.revision));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, post.revision));
    REQUIRE(litryn_authored_lower_full(allocator, source, syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &result));
    REQUIRE(litryn_authored_result_check(result));
    litryn_authored_source_entry entry;
    REQUIRE(litryn_authored_result_source(result, 0, &entry));
    CHECK(entry.id.value == BENCH_SOURCE_ID && entry.revision == post.revision &&
          entry.length == expected_length);
    litryn_editor_view *view = NULL;
    const litryn_editor_view_request view_request = {
        source, syntax, result, {BENCH_SOURCE_ID}, post.revision, expected_length};
    REQUIRE(litryn_editor_view_create(allocator, &view_request, &view));
    CHECK(litryn_editor_view_block_count(view) == 1);
    litryn_editor_view_block block;
    REQUIRE(litryn_editor_view_block_at(view, 0, &block));
    CHECK(block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH);
    const bool shield = explicit_start != SIZE_MAX;
    CHECK(litryn_editor_view_run_count(view) == (shield ? 3u : 1u));
    size_t copied = 0;
    for (size_t i = 0; i < litryn_editor_view_run_count(view); ++i)
    {
        litryn_editor_view_run run;
        REQUIRE(litryn_editor_view_run_at(view, i, &run));
        const size_t origin_start = !shield || i == 0 ? 0
                                    : i == 1          ? explicit_start
                                                      : explicit_start + 8;
        const size_t origin_length = !shield  ? expected_length - 1
                                     : i == 0 ? explicit_start
                                     : i == 1 ? 8
                                              : 2;
        CHECK(run.fragment.kind == (shield && i == 1 ? LITRYN_AUTHORED_TEXT_EXPLICIT_SPACE
                                                     : LITRYN_AUTHORED_TEXT_LITERAL_BYTES));
        CHECK(run.fragment.origin.start == origin_start &&
              run.fragment.origin.length == origin_length);
        CHECK(run.fragment.origin.source_entry == 0);
        CHECK(run.fragment.origin.role == LITRYN_AUTHORED_ORIGIN_TEXT_FRAGMENT);
        size_t length;
        REQUIRE(litryn_editor_view_copy_run_text(
            view, i, source, (litryn_source_id){BENCH_SOURCE_ID}, post.revision, expected_length,
            actual + copied, expected_length - copied, &length, NULL));
        copied += length;
    }
    CHECK(copied == display_length && memcmp(actual, display, display_length) == 0);
    litryn_editor_caret_location_disposition located;
    litryn_editor_caret_location_reason reason;
    litryn_editor_selection_endpoint endpoint;
    const litryn_authored_edit_caret caret = {post.source_id, post.revision, post.start,
                                              post.start_affinity};
    /* Generic source replacement returns an endpoint, not the optional Unicode
     * collapsed-deletion API's canonical affinity. Map that exact endpoint. */
    REQUIRE(litryn_editor_selection_locate_endpoint(view, result, source, post.source_id,
                                                    post.revision, expected_length, caret, &located,
                                                    &reason, &endpoint, NULL));
    CHECK(located == LITRYN_EDITOR_CARET_LOCATION_FOUND &&
          reason == LITRYN_EDITOR_CARET_LOCATION_REASON_NONE);
    CHECK(endpoint.source.position == post.start && endpoint.source.affinity == affinity);
    CHECK(endpoint.target.kind == LITRYN_EDITOR_VISUAL_RUN);
    CHECK(endpoint.target.index ==
          (shield && affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT ? 1u : 0u));
    CHECK(endpoint.target.display_byte_offset ==
          (shield && affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT ? 0 : post_position));
    litryn_editor_view_destroy(view);
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    free(actual);
    return true;
}

static bool verify_comparison_request(litryn_allocator allocator,
                                      const litryn_authored_text_edit_request *request,
                                      const char *before, size_t count, size_t operation)
{
    if (operation == 5)
    {
        return verify_comparison_transaction(allocator, before, count + 7, 3, count, NULL, 0,
                                             "aa \\space{}zz\n", 14, "aa  zz", 6, 3, 3,
                                             LITRYN_AUTHORED_EDIT_BEFORE_NEXT, false);
    }
    const size_t removed = request->selection.length;
    const size_t inserted = request->replacement_length;
    const size_t length = count + 7 - removed + inserted;
    char *expected = malloc(length);
    CHECK(expected != NULL);
    memcpy(expected, "aa ", 3);
    memcpy(expected + 3, request->replacement, inserted);
    memcpy(expected + 3 + inserted, before + 3 + removed, count + 4 - removed);
    const bool valid = verify_comparison_transaction(
        allocator, before, count + 7, 3, removed, request->replacement, inserted, expected, length,
        expected, length - 1, SIZE_MAX, 3 + inserted, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS,
        operation == 0);
    free(expected);
    return valid;
}

static bool unshielded_comparison(void)
{
    counting_allocator counter = {0};
    CHECK(verify_comparison_transaction(make_allocator(&counter), "aaWWzz\n", 7, 2, 2, NULL, 0,
                                        "aazz\n", 5, "aazz", 4, SIZE_MAX, 2,
                                        LITRYN_AUTHORED_EDIT_BEFORE_NEXT, false));
    CHECK(counter.live_bytes == 0 && counter.calls == counter.releases);
    puts("edit-comparison unshielded: [2,4) -> empty; source=aazz\\n post=2/BEFORE_NEXT verified");
    return true;
}

/* Every failure names the fixture/sample as well as the individual property. */
#define COMPARISON_CHECK(expression) \
    do \
    { \
        if (!(expression)) \
        { \
            fprintf(stderr, "comparison count=%zu piece_bytes=%zu operation=%zu sample=%zu: %s\n", \
                    count, piece_bytes, operation, sample, #expression); \
            fprintf(stderr, \
                    "  status=%d disposition=%d capability=%d copied=%zu inspected=%zu " \
                    "compared=%zu allocations=%zu allocated_bytes=%zu emitted=%zu\n", \
                    (int)status, (int)disposition, (int)capability, work.source_bytes_copied, \
                    work.context_bytes_inspected, work.source_bytes_compared, \
                    work.allocation_calls, work.allocated_bytes, work.emitted_insert_bytes); \
            return false; \
        } \
    } while (0)

static bool run_edit_comparison(size_t count, size_t piece_bytes)
{
    char *bytes = malloc(count + 7);
    char *payload = malloc(count);
    char *scratch = malloc(count + 7);
    CHECK(bytes != NULL && payload != NULL && scratch != NULL);
    memcpy(bytes, "aa ", 3);
    memset(bytes + 3, 'w', count);
    memcpy(bytes + 3 + count, " zz\n", 4);
    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *result = NULL;
    REQUIRE(litryn_source_create(allocator, bytes, count + 7, &source));
    if (piece_bytes != 0)
    {
        memset(scratch, 'v', count);
        for (size_t i = 0; i < count; i += piece_bytes)
        {
            const size_t length = count - i < piece_bytes ? count - i : piece_bytes;
            litryn_source_edit edit = {3 + i, length, scratch, length};
            REQUIRE(litryn_source_apply(source, litryn_source_revision(source), &edit, 1));
            edit.insert = bytes + 3 + i;
            REQUIRE(litryn_source_apply(source, litryn_source_revision(source), &edit, 1));
        }
        CHECK(litryn_source_tree_piece_count(source) ==
              2 + (count + piece_bytes - 1) / piece_bytes);
    }
    const litryn_u64 revision = litryn_source_revision(source);
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, revision));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, revision));
    REQUIRE(litryn_authored_lower_full(allocator, source, syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &result));
    litryn_authored_handle text;
    CHECK(find_text(result, 3, &text));
    /* Identical, first/middle/last mismatch, shorter, deletion, insertion. */
    for (size_t operation = 0; operation < 7; ++operation)
    {
        memset(payload, 'w', count);
        if (operation >= 1 && operation <= 3)
            payload[operation == 1 ? 0 : operation == 2 ? count / 2 : count - 1] = 'x';
        const size_t removed = operation == 6 ? 0 : count;
        const size_t inserted = operation == 5 ? 0 : operation == 4 ? count - 1 : count;
        /* Requested literal units and finalized source spelling are distinct.
         * Empty replacement preserves both separators by shielding the right one. */
        const size_t finalized_removed = operation == 5 ? count + 1 : removed;
        const size_t finalized_inserted = operation == 5 ? 8 : inserted;
        const char *const finalized_payload = operation == 5 ? "\\space{}" : payload;
        const litryn_authored_text_edit_request request = {
            .source = source,
            .syntax = syntax,
            .result = result,
            .source_id = {BENCH_SOURCE_ID},
            .expected_revision = revision,
            .expected_length = count + 7,
            .target_kind = LITRYN_AUTHORED_EDIT_TEXT,
            .target = text,
            .selection = {3, removed, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                          removed == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                       : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
            .replacement = inserted == 0 ? NULL : payload,
            .replacement_length = inserted};
        litryn_authored_edit_measurement work;
        double samples[SAMPLE_COUNT];
        for (size_t sample = 0; sample < SAMPLE_COUNT; ++sample)
        {
            struct timespec start;
            struct timespec end;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
            litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_TARGET;
            work = (litryn_authored_edit_measurement){0};
            const size_t live_before = counter.live_bytes;
            const size_t calls_before = counter.calls;
            CHECK(time_now(&start));
            const litryn_result status = litryn_authored_text_edit_plan_create(
                allocator, &request, &plan, &disposition, &capability, &work);
            CHECK(time_now(&end));
            samples[sample] = elapsed_ms(start, end);
            COMPARISON_CHECK(status == LITRYN_OK);
            COMPARISON_CHECK(plan != NULL);
            COMPARISON_CHECK(disposition == (operation == 0 ? LITRYN_AUTHORED_EDIT_NOOP
                                                            : LITRYN_AUTHORED_EDIT_PREPARED));
            COMPARISON_CHECK(capability == LITRYN_AUTHORED_EDIT_CAPABLE);
            COMPARISON_CHECK(work.source_bytes_compared == (operation < 4 ? count : 0));
            COMPARISON_CHECK(work.allocation_calls == 4);
            COMPARISON_CHECK(counter.calls - calls_before == 4);
            COMPARISON_CHECK(work.replacement_bytes_inspected == inserted);
            /* Exactly one complete Text copy, excluding the terminal LF. The
             * shield additionally inspects the following 'z' via a source cursor;
             * it does not copy it or acquire another context/projection.
             * Other payloads inspect the retained space and preceding prose byte
             * to exclude a command-header join, without another source copy. */
            /* The `\\-` and comment checks read the byte before the edit (two copies) and the
             * comment check the byte after it. */
            COMPARISON_CHECK(work.source_bytes_copied == count + 8);
            COMPARISON_CHECK(work.context_bytes_inspected ==
                             count + 9 + (operation == 5 ? 1u : 2u));
            COMPARISON_CHECK(work.profile_allocation_calls == 0);
            COMPARISON_CHECK(work.emitted_insert_bytes ==
                             (operation == 0 ? 0 : finalized_inserted));
            COMPARISON_CHECK(work.emitted_edit_count == (operation == 0 ? 0u : 1u));
            litryn_authored_edit_post_selection post;
            REQUIRE(litryn_authored_text_edit_plan_post_selection(plan, &post));
            size_t footprint_start;
            size_t footprint_length;
            REQUIRE(litryn_authored_text_edit_plan_footprint(plan, &footprint_start,
                                                             &footprint_length));
            COMPARISON_CHECK(footprint_start == 3);
            COMPARISON_CHECK(footprint_length == finalized_removed);
            COMPARISON_CHECK(post.start == 3 + inserted);
            COMPARISON_CHECK(post.length == 0);
            COMPARISON_CHECK(post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT);
            COMPARISON_CHECK(post.source_id.value == BENCH_SOURCE_ID);
            COMPARISON_CHECK(post.start_affinity == (inserted == 0
                                                         ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                         : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS));
            COMPARISON_CHECK(post.end_affinity == post.start_affinity);
            COMPARISON_CHECK(post.revision == revision + (operation == 0 ? 0u : 1u));
            COMPARISON_CHECK(litryn_authored_text_edit_plan_edit_count(plan) ==
                             (operation == 0 ? 0u : 1u));
            if (operation != 0)
            {
                litryn_source_edit edit;
                REQUIRE(litryn_authored_text_edit_plan_edit(plan, 0, &edit));
                COMPARISON_CHECK(edit.start == 3);
                COMPARISON_CHECK(edit.delete_length == finalized_removed);
                COMPARISON_CHECK(edit.insert_length == finalized_inserted);
                COMPARISON_CHECK(memcmp(edit.insert, finalized_payload, finalized_inserted) == 0);
            }
            /* Read-only planning is checked after EVERY sample, outside timing. */
            COMPARISON_CHECK(litryn_source_revision(source) == revision);
            COMPARISON_CHECK(litryn_source_length(source) == count + 7);
            REQUIRE(litryn_source_copy(source, revision, 0, count + 7, scratch));
            COMPARISON_CHECK(memcmp(scratch, bytes, count + 7) == 0);
            litryn_authored_text_edit_plan_destroy(plan);
            COMPARISON_CHECK(counter.live_bytes == live_before);
        }
        qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), compare_double);
        printf("edit-comparison bytes=%zu piece_bytes=%zu pieces=%zu operation=%zu "
               "plan_ms=%.6f min_ms=%.6f max_ms=%.6f allocations=%zu allocated_bytes=%zu "
               "validation_bytes=%zu "
               "source_copies=%zu compared_bytes=%zu owned_payload_bytes=%zu edits=%zu\n",
               count, piece_bytes, litryn_source_tree_piece_count(source), operation,
               samples[SAMPLE_COUNT / 2], samples[0], samples[SAMPLE_COUNT - 1],
               work.allocation_calls, work.allocated_bytes, work.context_bytes_inspected,
               work.source_bytes_copied, work.source_bytes_compared, work.emitted_insert_bytes,
               work.emitted_edit_count);
        printf("  request=[3,%zu) payload_bytes=%zu status=OK disposition=%s capability=CAPABLE "
               "finalized=[3,%zu) spelling=%s finalized_bytes=%zu post=%zu/%s revision=%" PRIu64
               " replacement_inspected=%zu boundary_inspected=%zu fragments=%zu "
               "authored_records=%zu syntax_records=%zu profile_allocations=%zu samples_ms=",
               3 + removed, inserted, operation == 0 ? "NOOP" : "PREPARED",
               operation == 0 ? 3 : 3 + finalized_removed,
               operation == 0   ? "none"
               : operation == 5 ? "\\space{}"
                                : "literal-payload",
               operation == 0 ? 0 : finalized_inserted, 3 + inserted,
               inserted == 0 ? "BEFORE_NEXT" : "AFTER_PREVIOUS", revision + (operation != 0),
               work.replacement_bytes_inspected, work.generated_boundary_bytes_inspected,
               work.text_fragments_inspected, work.authored_records_inspected,
               work.syntax_records_inspected, work.profile_allocation_calls);
        for (size_t i = 0; i < SAMPLE_COUNT; ++i)
            printf("%s%.6f", i == 0 ? "" : ",", samples[i]);
        putchar('\n');
        CHECK(verify_comparison_request(allocator, &request, bytes, count, operation));
    }
    CHECK(litryn_source_revision(source) == revision);
    REQUIRE(litryn_source_copy(source, revision, 3, count, scratch));
    CHECK(memcmp(scratch, bytes + 3, count) == 0);
    litryn_authored_result_destroy(result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    free(scratch);
    free(payload);
    free(bytes);
    CHECK(counter.live_bytes == 0 && counter.calls == counter.releases);
    return true;
}

#undef COMPARISON_CHECK

static bool edit_comparison_matrix(bool smoke)
{
    const size_t sizes[] = {32, 4096, 65536};
    const size_t pieces[] = {0, 64, 1};
    if (smoke)
    {
        CHECK(run_edit_comparison(32, 0));
        CHECK(run_edit_comparison(32, 1));
        CHECK(unshielded_comparison());
        puts("edit-comparison smoke complete: 14 operation rows, 9 samples each, unshielded "
             "deletion verified");
        return true;
    }
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
        for (size_t j = 0; j < sizeof(pieces) / sizeof(pieces[0]); ++j)
            if (!run_edit_comparison(sizes[i], pieces[j]))
                return false;
    CHECK(unshielded_comparison());
    puts("edit-comparison complete: 63 operation rows, 9 samples each, unshielded deletion "
         "verified");
    return true;
}
#endif
