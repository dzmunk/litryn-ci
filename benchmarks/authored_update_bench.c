#include "authored_check.h"
#include "syntax_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "authored_update.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "litryn/version.h"

#define BENCH_SOURCE_ID UINT64_C(401)

typedef struct counting_allocator
{
    size_t calls;
    size_t releases;
    size_t live_bytes;
    size_t peak_bytes;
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

static bool succeeded(litryn_result status)
{
    if (status != LITRYN_OK)
    {
        fprintf(stderr, "benchmark failed: %s\n", litryn_result_string(status));
        return false;
    }
    return true;
}

static bool get_time(struct timespec *out)
{
    return timespec_get(out, TIME_UTC) == TIME_UTC;
}

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static void print_index_work(const char *label, litryn_blocks_work publication,
                             litryn_blocks_work cleanup, litryn_blocks_index_info info)
{
    printf("  %s_index shape records=%zu views=%zu leaves=%zu nodes=%zu height=%zu slack=%zu "
           "payload=%zu/%zu descriptors=%zu/%zu boundary_records=%zu paths=%zu/%zu "
           "shared_subtrees=%zu query=%zu/%zu/%zu validation=%zu/%zu/%zu "
           "retains=%zu/%zu releases=%zu/%zu reclaimed=%zu/%zu\n",
           label, info.records, info.views, info.leaves, info.nodes, info.height,
           info.unused_view_slots, publication.payload_records_appended,
           publication.payload_records_copied, publication.descriptors_visited,
           publication.descriptors_created, publication.boundary_records_measured,
           publication.index_nodes_visited, publication.index_nodes_created,
           publication.shared_subtrees, publication.query_index_nodes,
           publication.query_descriptors, publication.query_records_measured,
           publication.validation_index_nodes, publication.validation_descriptors,
           publication.validation_records, publication.index_retains, publication.payload_retains,
           publication.index_releases + cleanup.index_releases,
           publication.payload_releases + cleanup.payload_releases,
           publication.index_nodes_reclaimed + cleanup.index_nodes_reclaimed,
           publication.payload_blocks_reclaimed + cleanup.payload_blocks_reclaimed);
}

#define REQUIRE(expr) \
    do \
    { \
        if (!succeeded(expr)) \
            return false; \
    } while (0)
#define STAMP(n) \
    do \
    { \
        if (!get_time(&stamp[n])) \
            return false; \
    } while (0)

typedef enum edit_distribution
{
    EDIT_DISTRIBUTED,
    EDIT_CLUSTERED,
    EDIT_SAME_OWNER,
    EDIT_LARGE_REMOVAL
} edit_distribution;

static const char *distribution_name(edit_distribution distribution)
{
    switch (distribution)
    {
        case EDIT_CLUSTERED:
            return "clustered";
        case EDIT_SAME_OWNER:
            return "same-owner";
        case EDIT_LARGE_REMOVAL:
            return "large-removal";
        case EDIT_DISTRIBUTED:
        default:
            return "distributed";
    }
}

static bool run(size_t paragraphs, size_t position, size_t edit_count,
                edit_distribution distribution, bool configured_root)
{
    const size_t width = 9;
    const char explicit_prefix[] = "\\style(basic, font-size: 12pt,)\n\\document(style: basic) \n";
    const char explicit_suffix[] = "\n";
    const size_t prefix = configured_root ? sizeof(explicit_prefix) - 1 : 0;
    const size_t suffix = configured_root ? sizeof(explicit_suffix) - 1 : 0;
    if (paragraphs == 0 || paragraphs > 99999 || paragraphs > SIZE_MAX / width)
        return false;
    const size_t body_length = paragraphs * width;
    if (body_length > SIZE_MAX - prefix || body_length + prefix > SIZE_MAX - suffix)
        return false;
    const size_t length = prefix + body_length + suffix;
    char *bytes = malloc(length);
    if (bytes == NULL)
        return false;
    if (configured_root)
        memcpy(bytes, explicit_prefix, prefix);
    for (size_t i = 0; i < paragraphs; ++i)
    {
        char unit[10];
        if (snprintf(unit, sizeof(unit), "P%05zu.\n\n", i) != 9)
            return false;
        memcpy(bytes + prefix + i * width, unit, width);
    }
    if (configured_root)
        memcpy(bytes + prefix + body_length, explicit_suffix, suffix);
    counting_allocator counter = {0};
    litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *old = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_result *oracle = NULL;
    litryn_authored_sidecar *old_sc = NULL;
    litryn_authored_sidecar *next_sc = NULL;
    litryn_authored_update_measurement initial;
    struct timespec stamp[13];
    STAMP(0);
    REQUIRE(litryn_source_create(allocator, bytes, length, &source));
    free(bytes);
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    STAMP(1);
    REQUIRE(litryn_authored_update_initialize(
        allocator, source, syntax, (litryn_source_id){BENCH_SOURCE_ID}, &old, &old_sc, &initial));
    STAMP(2);
    const double setup_frontend = elapsed_ms(stamp[0], stamp[1]);
    const double setup_authored = elapsed_ms(stamp[1], stamp[2]);
    const size_t initial_live = counter.live_bytes;
    const size_t initial_calls = counter.calls;
    if (edit_count == 0 || edit_count > 32)
        return false;
    litryn_source_edit edits[32];
    litryn_text_change changes[32];
    char replacements[32];
    size_t new_length = length;
    if (distribution == EDIT_LARGE_REMOVAL)
    {
        const size_t removed_paragraphs = paragraphs / 4;
        const size_t offset = prefix + (paragraphs - removed_paragraphs) / 2 * width;
        const size_t removed_bytes = removed_paragraphs * width;
        if (edit_count != 1 || removed_paragraphs == 0)
            return false;
        edits[0] = (litryn_source_edit){offset, removed_bytes, NULL, 0};
        changes[0] = (litryn_text_change){offset, removed_bytes, 0};
        new_length -= removed_bytes;
    }
    else if (edit_count == 1)
    {
        const size_t offset = prefix + (position == 0   ? 0
                                        : position == 1 ? paragraphs / 2
                                                        : paragraphs - 1) *
                                           width;
        edits[0] = (litryn_source_edit){offset, 7, "Alpha \\strong{bold}.", 20};
        changes[0] = (litryn_text_change){offset, 7, 20};
        new_length += 13;
    }
    else
    {
        const size_t spacing = 4;
        const size_t clustered_span = (edit_count - 1) * spacing;
        if (distribution == EDIT_CLUSTERED && paragraphs <= clustered_span + 2)
            return false;
        if (distribution == EDIT_SAME_OWNER && edit_count != 2)
            return false;
        for (size_t i = 0; i < edit_count; ++i)
        {
            size_t paragraph = (i + 1) * paragraphs / (edit_count + 1);
            size_t within = 1;
            if (distribution == EDIT_CLUSTERED)
                paragraph = (paragraphs - clustered_span) / 2 + i * spacing;
            else if (distribution == EDIT_SAME_OWNER)
            {
                paragraph = paragraphs / 2;
                within = 1 + i * 2;
            }
            replacements[i] = (char)('A' + (i % 20));
            edits[i] =
                (litryn_source_edit){prefix + paragraph * width + within, 1, &replacements[i], 1};
            changes[i] = (litryn_text_change){edits[i].start, 1, 1};
        }
    }
    const litryn_text_transition transition = {1, 2, length, new_length, changes, edit_count};
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_update_plan *plan = NULL;
    counter.peak_bytes = initial_live;
    STAMP(0);
    REQUIRE(litryn_source_apply(source, 1, edits, edit_count));
    STAMP(1);
    REQUIRE(litryn_token_stream_update(tokens, source, &transition));
    STAMP(2);
    REQUIRE(litryn_syntax_tree_update_evidenced(syntax, source, tokens, &transition, &evidence));
    STAMP(3);
    REQUIRE(litryn_authored_update_plan_create(old, old_sc, source, syntax,
                                               (litryn_source_id){BENCH_SOURCE_ID}, &transition,
                                               evidence, &plan));
    STAMP(4);
    REQUIRE(litryn_authored_update_plan_lower(plan));
    STAMP(5);
    REQUIRE(litryn_authored_update_plan_publish(plan, &next, &next_sc));
    STAMP(6);
    litryn_authored_update_measurement m = litryn_authored_update_plan_measure(plan);
    const size_t boundary_records = evidence->boundary_records;
    const size_t evidence_regions = evidence->region_count;
    const size_t published_record_views = evidence->record_views_published;
    const size_t published_ledger_views = evidence->ledger_views_published;
    litryn_authored_update_plan_destroy(plan);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(old_sc);
    litryn_authored_result_destroy(old);
    STAMP(7);
    const size_t update_calls = counter.calls - initial_calls;
    const size_t update_live = counter.live_bytes;
    const size_t update_peak = counter.peak_bytes;
    const litryn_incremental_stats lex = tokens->stats;
    const litryn_incremental_stats parse = syntax->stats;
    const size_t syntax_views = litryn_blocks_view_count(&syntax->records);
    const size_t token_views = litryn_blocks_view_count(&tokens->tokens);
    litryn_blocks_index_info token_index;
    litryn_blocks_index_info syntax_index;
    litryn_blocks_index_info ledger_index;
    REQUIRE(litryn_blocks_index_info_get(&tokens->tokens, &token_index));
    REQUIRE(litryn_blocks_index_info_get(&syntax->records, &syntax_index));
    REQUIRE(litryn_blocks_index_info_get(&syntax->ledger, &ledger_index));
    litryn_token_stream *full_tokens = NULL;
    litryn_syntax_tree *full_syntax = NULL;
    STAMP(8);
    REQUIRE(litryn_token_stream_create(allocator, &full_tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &full_syntax));
    REQUIRE(litryn_token_stream_lex(full_tokens, source, 2));
    REQUIRE(litryn_syntax_tree_parse(full_syntax, source, full_tokens, 2));
    STAMP(9);
    REQUIRE(litryn_authored_lower_full(allocator, source, full_syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &oracle));
    STAMP(10);
    REQUIRE(litryn_authored_result_check(next));
    bool equal = false;
    REQUIRE(litryn_authored_result_equal(next, oracle, &equal));
    if (!equal)
    {
        fprintf(stderr, "oracle mismatch\n");
        return false;
    }
    STAMP(11);
    const litryn_authored_measurement shape = litryn_authored_measure(oracle);
    printf("configuration=%s paragraphs=%zu position=%zu changes=%zu distribution=%s islands=%zu "
           "bytes=%zu "
           "cst=%zu authored=%zu "
           "fragments=%zu origins=%zu "
           "full_payload=%zu setup_frontend_ms=%.3f setup_full_and_conversion_ms=%.3f\n",
           configured_root ? "explicit" : "implicit", paragraphs, position, edit_count,
           distribution_name(distribution), evidence_regions, litryn_source_length(source),
           litryn_syntax_tree_node_count(syntax), shape.nodes, shape.text_fragments, shape.origins,
           shape.minimum_payload_bytes, setup_frontend, setup_authored);
    printf("  ms source=%.3f lex=%.3f parser_evidence=%.3f discovery=%.3f lowering=%.3f "
           "publication_plus_sidecar=%.3f cleanup=%.3f total=%.3f oracle_frontend=%.3f "
           "oracle_lower=%.3f "
           "audit=%.3f\n",
           elapsed_ms(stamp[0], stamp[1]), elapsed_ms(stamp[1], stamp[2]),
           elapsed_ms(stamp[2], stamp[3]), elapsed_ms(stamp[3], stamp[4]),
           elapsed_ms(stamp[4], stamp[5]), elapsed_ms(stamp[5], stamp[6]),
           elapsed_ms(stamp[6], stamp[7]), elapsed_ms(stamp[0], stamp[7]),
           elapsed_ms(stamp[8], stamp[9]), elapsed_ms(stamp[9], stamp[10]),
           elapsed_ms(stamp[10], stamp[11]));
    printf("  work reason=%d full=%zu reinit=%zu lex_bytes=%zu lex_regions=%zu/%zu "
           "lex_changes=%zu candidates=%zu parser_bytes=%zu parser_records=%zu "
           "ledger_copies=%zu "
           "reused_cst=%zu reused_cst_views=%zu token_reused_views=%zu token_views=%zu "
           "cst_views=%zu published_views=%zu/%zu boundary=%zu evidence=%zu/%zu/%zu owners=%zu "
           "sidecar=%zu "
           "cache=%zu cache_relations=%zu diagnostics=%zu eligibility=%zu seeks=%zu spelling=%zu "
           "lower_records=%zu lower_origins=%zu lower_validation=%zu/%zu\n",
           (int)m.reason, m.full_lower_calls, m.reusable_initializations, lex.bytes,
           lex.lexical_regions, lex.lexical_merges, lex.change_entries, lex.mapping_candidates,
           parse.bytes, parse.records, parse.secondary_publication.payload_records_copied,
           parse.reused_records, parse.reused_views, lex.reused_views, token_views, syntax_views,
           published_record_views, published_ledger_views, boundary_records, m.evidence_regions,
           m.normalized_regions, m.merged_regions, m.owner_queries, m.sidecar_entries,
           m.lowering.syntax_metadata_records_visited, m.lowering.syntax_relations_visited,
           m.lowering.syntax_diagnostics, m.eligibility_records, m.lowering.source_seeks,
           m.lowering.source_bytes_inspected, m.lowering.semantic_records_produced,
           m.lowering.authored_origins, m.lowering.validation_records_visited,
           m.lowering.validation_relations_visited);
    printf("  storage records=%zu shell=%zu/%zu relations=%zu origins=%zu maps=%zu/%zu "
           "sequence=%zu/%zu "
           "locators=%zu/%zu validation=%zu/%zu/%zu/%zu shared_pages=%zu created_pages=%zu "
           "catalog=%zu/%zu retains=%zu releases=%zu rebases=%zu/%zu\n",
           m.storage.semantic_records_copied_or_created, m.storage.shell_records_created,
           m.storage.shell_targets_translated, m.storage.relationship_entries_created,
           m.storage.origin_records_created, m.storage.mapping_entries_changed,
           m.storage.mapping_path_nodes_created, m.storage.sequence_items_created,
           m.storage.sequence_nodes_created, m.storage.origin_locators_changed,
           m.storage.origin_placement_paths_created, m.storage.validation_records_visited,
           m.storage.validation_relations_visited, m.storage.validation_summaries_visited,
           m.storage.validation_boundaries_visited, m.storage.semantic_pages_shared,
           m.storage.semantic_pages_created, m.storage.catalog_entries_added,
           m.storage.catalog_entries_removed, m.storage.retains, m.storage.releases,
           m.storage.placement_rebases, m.storage.placement_rebase_items);
    print_index_work("token", lex.primary_publication, lex.primary_cleanup, token_index);
    print_index_work("cst", parse.primary_publication, parse.primary_cleanup, syntax_index);
    print_index_work("ledger", parse.secondary_publication, parse.secondary_cleanup, ledger_index);
    printf("  whole_allocator bytes initial=%zu current=%zu peak_update=%zu extra_peak=%zu "
           "update_calls=%zu setup_calls=%zu managed_storage_alloc_bytes=%zu managed_peak=%zu\n",
           initial_live, update_live, update_peak, update_peak - initial_live, update_calls,
           initial_calls, m.storage.allocated_bytes, m.storage.peak_temporary_bytes);
    litryn_authored_result_destroy(oracle);
    litryn_syntax_tree_destroy(full_syntax);
    litryn_token_stream_destroy(full_tokens);
    litryn_authored_sidecar_destroy(next_sc);
    litryn_authored_result_destroy(next);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    if (counter.live_bytes != 0 || counter.calls != counter.releases)
    {
        fprintf(stderr, "allocation imbalance\n");
        return false;
    }
    return m.reason == LITRYN_AUTHORED_UPDATE_LOCAL && m.full_lower_calls == 0 &&
           m.lowering.syntax_metadata_records_visited < 100 * (edit_count + 1) &&
           m.sidecar_entries == 2 && evidence_regions <= edit_count;
}

static bool run_fallback(void)
{
    const char initial[] = "Alpha.\n\nBeta.\n\nLast.\n";
    const char replacement[] = "\\document{} Body \n";
    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *old = NULL;
    litryn_authored_result *next = NULL;
    litryn_authored_result *oracle = NULL;
    litryn_authored_sidecar *old_sidecar = NULL;
    litryn_authored_sidecar *next_sidecar = NULL;
    litryn_syntax_evidence *evidence = NULL;
    litryn_authored_update_plan *plan = NULL;
    struct timespec stamp[12];
    REQUIRE(litryn_source_create(allocator, initial, sizeof(initial) - 1, &source));
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_update_initialize(
        allocator, source, syntax, (litryn_source_id){BENCH_SOURCE_ID}, &old, &old_sidecar, NULL));
    const litryn_source_edit edit = {0, sizeof(initial) - 1, replacement, sizeof(replacement) - 1};
    const litryn_text_change change = {0, sizeof(initial) - 1, sizeof(replacement) - 1};
    const litryn_text_transition transition = {
        1, 2, sizeof(initial) - 1, sizeof(replacement) - 1, &change, 1};
    STAMP(0);
    REQUIRE(litryn_source_apply(source, 1, &edit, 1));
    STAMP(1);
    REQUIRE(litryn_token_stream_update(tokens, source, &transition));
    STAMP(2);
    REQUIRE(litryn_syntax_tree_update_evidenced(syntax, source, tokens, &transition, &evidence));
    STAMP(3);
    REQUIRE(litryn_authored_update_plan_create(old, old_sidecar, source, syntax,
                                               (litryn_source_id){BENCH_SOURCE_ID}, &transition,
                                               evidence, &plan));
    STAMP(4);
    REQUIRE(litryn_authored_update_plan_lower(plan));
    STAMP(5);
    REQUIRE(litryn_authored_update_plan_publish(plan, &next, &next_sidecar));
    STAMP(6);
    const litryn_authored_update_measurement measured = litryn_authored_update_plan_measure(plan);
    const size_t boundary_records = evidence->boundary_records;
    litryn_authored_update_plan_destroy(plan);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_sidecar_destroy(old_sidecar);
    litryn_authored_result_destroy(old);
    STAMP(7);
    REQUIRE(litryn_authored_lower_full(allocator, source, syntax,
                                       (litryn_source_id){BENCH_SOURCE_ID}, &oracle));
    STAMP(8);
    bool equal = false;
    REQUIRE(litryn_authored_result_equal(next, oracle, &equal));
    if (!equal)
        return false;
    STAMP(9);
    printf("fallback explicit_document bytes=%zu reason=%d full=%zu reinit=%zu reusable=%d\n",
           sizeof(replacement) - 1, (int)measured.reason, measured.full_lower_calls,
           measured.reusable_initializations, litryn_authored_sidecar_reusable(next_sidecar));
    printf("  ms source=%.3f lex=%.3f parser_evidence=%.3f discovery=%.3f "
           "full_lower_and_rebuild=%.3f publication_plus_sidecar=%.3f cleanup=%.3f "
           "total=%.3f independent_oracle=%.3f comparison=%.3f\n",
           elapsed_ms(stamp[0], stamp[1]), elapsed_ms(stamp[1], stamp[2]),
           elapsed_ms(stamp[2], stamp[3]), elapsed_ms(stamp[3], stamp[4]),
           elapsed_ms(stamp[4], stamp[5]), elapsed_ms(stamp[5], stamp[6]),
           elapsed_ms(stamp[6], stamp[7]), elapsed_ms(stamp[0], stamp[7]),
           elapsed_ms(stamp[7], stamp[8]), elapsed_ms(stamp[8], stamp[9]));
    printf("  work parser_records=%zu boundary=%zu full_cache=%zu full_semantic=%zu "
           "full_origins=%zu sidecar=%zu eligibility=%zu full_validation=%zu/%zu\n",
           syntax->stats.records, boundary_records,
           measured.full_lowering.syntax_metadata_records_visited,
           measured.full_lowering.semantic_records_produced,
           measured.full_lowering.authored_origins, measured.sidecar_entries,
           measured.eligibility_records, measured.full_lowering.validation_records_visited,
           measured.full_lowering.validation_relations_visited);
    litryn_authored_result_destroy(oracle);
    litryn_authored_sidecar_destroy(next_sidecar);
    litryn_authored_result_destroy(next);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    return measured.reason != LITRYN_AUTHORED_UPDATE_LOCAL && measured.full_lower_calls == 1 &&
           counter.live_bytes == 0 && counter.calls == counter.releases;
}

int main(int argc, char **argv)
{
    printf("Litryn parser-driven authored update: timespec_get(TIME_UTC) wall clock; "
           "not guaranteed monotonic. Independent full-oracle audits outside update.\n");
    if (argc >= 2 && argc <= 5)
    {
        char *end = NULL;
        unsigned long n = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || n == 0 || n > 99999)
            return EXIT_FAILURE;
        if (argc >= 3)
        {
            char *change_end = NULL;
            unsigned long changes = strtoul(argv[2], &change_end, 10);
            edit_distribution distribution = EDIT_DISTRIBUTED;
            if (argc >= 4 && strcmp(argv[3], "clustered") == 0)
                distribution = EDIT_CLUSTERED;
            else if (argc >= 4 && strcmp(argv[3], "same-owner") == 0)
                distribution = EDIT_SAME_OWNER;
            else if (argc >= 4 && strcmp(argv[3], "removal") == 0)
                distribution = EDIT_LARGE_REMOVAL;
            else if (argc >= 4 && strcmp(argv[3], "distributed") != 0)
                return EXIT_FAILURE;
            const bool configured_root = argc == 5 && strcmp(argv[4], "explicit") == 0;
            if (change_end == argv[2] || *change_end != '\0' || changes == 0 || changes > 32 ||
                (argc == 5 && !configured_root) ||
                !run((size_t)n, 1, (size_t)changes, distribution, configured_root))
                return EXIT_FAILURE;
        }
        else
            for (size_t p = 0; p < 3; ++p)
                if (!run((size_t)n, p, 1, EDIT_DISTRIBUTED, false))
                    return EXIT_FAILURE;
    }
    else if (argc == 1)
    {
        const size_t sizes[] = {1000, 8000, 32000};
        for (size_t i = 0; i < 3; ++i)
            for (size_t p = 0; p < 3; ++p)
                if (!run(sizes[i], p, 1, EDIT_DISTRIBUTED, false))
                    return EXIT_FAILURE;
        for (size_t i = 0; i < 3; ++i)
            if (!run(sizes[i], 1, 2, EDIT_DISTRIBUTED, false))
                return EXIT_FAILURE;
        for (size_t i = 0; i < 3; ++i)
            if (!run(sizes[i], 1, 2, EDIT_CLUSTERED, false))
                return EXIT_FAILURE;
        if (!run(8000, 1, 2, EDIT_SAME_OWNER, false))
            return EXIT_FAILURE;
        if (!run(8000, 1, 1, EDIT_LARGE_REMOVAL, false))
            return EXIT_FAILURE;
        const size_t batch_sizes[] = {2, 4, 8};
        for (size_t i = 0; i < 3; ++i)
            if (!run(8000, 1, batch_sizes[i], EDIT_DISTRIBUTED, false))
                return EXIT_FAILURE;
        for (size_t i = 0; i < 3; ++i)
        {
            if (!run(sizes[i], 1, 1, EDIT_DISTRIBUTED, true) ||
                !run(sizes[i], 1, 2, EDIT_DISTRIBUTED, true))
                return EXIT_FAILURE;
        }
    }
    else
        return EXIT_FAILURE;
    if (!run_fallback())
        return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
