#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "authored_internal.h"
#include "authored_lower.h"
#include "litryn/lexer.h"
#include "litryn/source.h"
#include "litryn/syntax.h"
#include "litryn/version.h"
#include "syntax_internal.h"

#define BENCH_SOURCE_ID UINT64_C(401)

typedef struct counting_allocator
{
    size_t calls;
    size_t releases;
    size_t live_bytes;
    size_t peak_bytes;
} counting_allocator;

typedef struct frontend
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
} frontend;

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

static void frontend_destroy(frontend *value)
{
    litryn_syntax_tree_destroy(value->syntax);
    litryn_token_stream_destroy(value->tokens);
    litryn_source_destroy(value->source);
    *value = (frontend){0};
}

static bool frontend_build(frontend *value, const void *bytes, size_t length)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *value = (frontend){0};
    return succeeded(litryn_source_create(allocator, bytes, length, &value->source)) &&
           succeeded(litryn_token_stream_create(allocator, &value->tokens)) &&
           succeeded(litryn_syntax_tree_create(allocator, &value->syntax)) &&
           succeeded(litryn_token_stream_lex(value->tokens, value->source, 1)) &&
           succeeded(litryn_syntax_tree_parse(value->syntax, value->source, value->tokens, 1));
}

static bool frontend_refresh(frontend *value)
{
    const litryn_u64 revision = litryn_source_revision(value->source);
    return succeeded(litryn_token_stream_lex(value->tokens, value->source, revision)) &&
           succeeded(
               litryn_syntax_tree_parse(value->syntax, value->source, value->tokens, revision));
}

static bool make_paragraphs(size_t count, unsigned char **out_bytes, size_t *out_length)
{
    const size_t unit_length = 9;
    unsigned char *bytes;
    size_t length;
    if (count > 99999 || count > SIZE_MAX / unit_length)
    {
        return false;
    }
    length = count * unit_length;
    if (!succeeded(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes)))
    {
        return false;
    }
    for (size_t i = 0; i < count; ++i)
    {
        char unit[10];
        if (snprintf(unit, sizeof(unit), "P%05zu.\n\n", i) != 9)
        {
            litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
            return false;
        }
        memcpy(bytes + i * unit_length, unit, unit_length);
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static bool make_construct(size_t binding_count, unsigned char **out_bytes, size_t *out_length)
{
    unsigned char *bytes;
    size_t capacity;
    size_t length = 0;
    int written;
    if (binding_count > (SIZE_MAX - 32) / 48)
    {
        return false;
    }
    capacity = binding_count * 48 + 32;
    if (!succeeded(litryn_allocate(litryn_allocator_system(), capacity, 1, (void **)&bytes)))
    {
        return false;
    }
#define APPEND_FORMAT(...) \
    do \
    { \
        written = snprintf((char *)bytes + length, capacity - length, __VA_ARGS__); \
        if (written < 0 || (size_t)written >= capacity - length) \
        { \
            litryn_deallocate(litryn_allocator_system(), bytes, capacity, 1); \
            return false; \
        } \
        length += (size_t)written; \
    } while (0)
    APPEND_FORMAT("\\thing(");
    for (size_t i = 0; i < binding_count; ++i)
    {
        if ((i & 1u) == 0)
        {
            APPEND_FORMAT("p%05zu: %zu,", i, i);
        }
        else
        {
            APPEND_FORMAT("p%05zu: 10cm / %zu,", i, i + 1);
        }
    }
    APPEND_FORMAT("){X}");
#undef APPEND_FORMAT
    {
        unsigned char *exact;
        if (!succeeded(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&exact)))
        {
            litryn_deallocate(litryn_allocator_system(), bytes, capacity, 1);
            return false;
        }
        memcpy(exact, bytes, length);
        litryn_deallocate(litryn_allocator_system(), bytes, capacity, 1);
        bytes = exact;
    }
    *out_bytes = bytes;
    *out_length = length;
    return true;
}

static void print_work(const litryn_authored_reuse_measurement *work)
{
    printf(" pages_created=%zu pages_imported=%zu records_created=%zu relations_created=%zu"
           " sequence_items=%zu sequence_nodes=%zu"
           " maps_changed=%zu map_paths=%zu catalog_added=%zu"
           " dense_holes=%zu dense_tail_candidates=%zu"
           " catalog_removed=%zu origins_created=%zu groups_created=%zu locators_changed=%zu"
           " placement_paths=%zu validation_records=%zu validation_relations=%zu"
           " validation_summaries=%zu validation_boundaries=%zu retains=%zu releases=%zu"
           " managed_allocations=%zu managed_live_bytes=%zu managed_peak_temporary=%zu"
           " pages_reclaimed=%zu rebases=%zu rebase_items=%zu",
           work->semantic_pages_created, work->semantic_pages_imported,
           work->semantic_records_copied_or_created, work->relationship_entries_created,
           work->sequence_items_created, work->sequence_nodes_created,
           work->mapping_entries_changed, work->mapping_path_nodes_created,
           work->catalog_entries_added, work->dense_holes_inspected,
           work->dense_tail_candidates_inspected, work->catalog_entries_removed,
           work->origin_records_created, work->origin_groups_created, work->origin_locators_changed,
           work->origin_placement_paths_created, work->validation_records_visited,
           work->validation_relations_visited, work->validation_summaries_visited,
           work->validation_boundaries_visited, work->retains, work->releases, work->allocations,
           work->allocated_bytes, work->peak_temporary_bytes, work->pages_reclaimed,
           work->placement_rebases, work->placement_rebase_items);
}

/* The root children of the source an edit made that start in [start, start + length), lowered
 * where they stand. */
static bool lower_made(const frontend *document, size_t start, size_t length,
                       counting_allocator *memory, litryn_authored_lower_measurement *work,
                       litryn_authored_result **out)
{
    const litryn_syntax_record *root = litryn_syntax_record_at(document->syntax, 0);
    litryn_authored_syntax_region region = {.first = 1 + root->as.node.metadata};
    size_t at = 0;
    while (region.first < root->as.node.entries && at < start)
    {
        const litryn_syntax_record *child = litryn_syntax_record_at(document->syntax, region.first);
        at += child->as.node.length;
        region.first += child->as.node.entries;
    }
    region.end = region.first;
    while (region.end < root->as.node.entries && at < start + length)
    {
        const litryn_syntax_record *child = litryn_syntax_record_at(document->syntax, region.end);
        at += child->as.node.length;
        region.end += child->as.node.entries;
    }
    return succeeded(
        litryn_authored_lower_region(make_allocator(memory), document->source, document->syntax,
                                     (litryn_source_id){BENCH_SOURCE_ID}, &region, work, out));
}

/* `count` root children from `first` replaced by all `made` holds, by the transition's change. */
static bool splice_root(const litryn_authored_result *old, const litryn_text_transition *transition,
                        const litryn_source *source, size_t first, size_t count,
                        const litryn_authored_result *made, litryn_authored_result **out,
                        litryn_authored_reuse_measurement *work)
{
    litryn_authored_handle content;
    litryn_authored_node_info info;
    litryn_authored_reuse_span span = {
        .first = first, .count = count, .replacement = made, .change_count = 1};
    litryn_authored_reuse_edit edit = {.transition = transition,
                                       .source_id = {BENCH_SOURCE_ID},
                                       .new_source = source,
                                       .spans = &span,
                                       .span_count = 1};
    if (!succeeded(litryn_authored_result_root_content(made, &content)) ||
        !succeeded(litryn_authored_result_node(made, content, &info)) ||
        !succeeded(litryn_authored_result_root_content(old, &edit.content)))
    {
        return false;
    }
    span.made = info.child_count;
    return succeeded(litryn_authored_reuse_splice(old, &edit, out, work));
}

static bool run_case(size_t paragraph_count)
{
    static const char replacement[] = "Changed \\strong{bold}.\n";
    unsigned char *bytes = NULL;
    size_t byte_length = 0;
    const size_t target = paragraph_count / 2;
    const size_t old_start = target * 9;
    const size_t old_length = 8;
    const size_t new_length = sizeof(replacement) - 1;
    frontend document = {0};
    litryn_authored_result *flat_old = NULL;
    litryn_authored_result *reusable_old = NULL;
    litryn_authored_result *made = NULL;
    litryn_authored_result *oracle = NULL;
    litryn_authored_result *updated = NULL;
    counting_allocator storage_memory = {0};
    counting_allocator made_memory = {0};
    counting_allocator oracle_memory = {0};
    litryn_authored_lower_measurement old_lower_work = {0};
    litryn_authored_lower_measurement made_lower_work = {0};
    litryn_authored_lower_measurement oracle_lower_work = {0};
    litryn_authored_reuse_measurement initialization_work = {0};
    litryn_authored_reuse_measurement update_work = {0};
    litryn_authored_reuse_storage_state old_state = {0};
    litryn_authored_reuse_storage_state shared_state = {0};
    litryn_authored_reuse_storage_state current_state = {0};
    litryn_text_change transition_change;
    litryn_text_transition transition;
    struct timespec start;
    struct timespec end;
    double old_lower_ms = 0.0;
    double initialization_ms = 0.0;
    double made_ms = 0.0;
    double source_frontend_ms = 0.0;
    double oracle_ms = 0.0;
    double update_ms = 0.0;
    double verification_ms = 0.0;
    double old_destroy_ms = 0.0;
    double current_destroy_ms = 0.0;
    size_t flat_bytes;
    size_t reusable_bytes;
    size_t update_calls_start;
    size_t update_live_start;
    size_t overall_peak_before_update;
    size_t update_peak_excess;
    size_t old_and_new_bytes;
    size_t current_only_bytes;
    bool equal = false;
    bool ok = false;

    if (!make_paragraphs(paragraph_count, &bytes, &byte_length) ||
        !frontend_build(&document, bytes, byte_length) || !get_time(&start) ||
        !succeeded(litryn_authored_lower_full_measured(
            make_allocator(&storage_memory), document.source, document.syntax,
            (litryn_source_id){BENCH_SOURCE_ID}, &old_lower_work, &flat_old)) ||
        !get_time(&end))
    {
        goto done;
    }
    old_lower_ms = elapsed_ms(start, end);
    flat_bytes = storage_memory.live_bytes;
    if (!get_time(&start) ||
        !succeeded(
            litryn_authored_reuse_initialize(flat_old, &reusable_old, &initialization_work)) ||
        !get_time(&end))
    {
        goto done;
    }
    initialization_ms = elapsed_ms(start, end);
    litryn_authored_result_destroy(flat_old);
    flat_old = NULL;
    reusable_bytes = storage_memory.live_bytes;
    if (!succeeded(litryn_authored_reuse_get_storage_state(reusable_old, NULL, &old_state)))
    {
        goto done;
    }

    transition_change = (litryn_text_change){old_start, old_length, new_length};
    transition = (litryn_text_transition){
        1, 2, byte_length, byte_length - old_length + new_length, &transition_change, 1};
    {
        const litryn_source_edit source_edit = {old_start, old_length, replacement, new_length};
        if (!get_time(&start) ||
            !succeeded(litryn_source_apply(document.source, 1, &source_edit, 1)) ||
            !frontend_refresh(&document) || !get_time(&end))
        {
            goto done;
        }
    }
    source_frontend_ms = elapsed_ms(start, end);
    if (!get_time(&start) ||
        !lower_made(&document, old_start, new_length, &made_memory, &made_lower_work, &made) ||
        !get_time(&end))
    {
        goto done;
    }
    made_ms = elapsed_ms(start, end);

    if (!get_time(&start) ||
        !succeeded(litryn_authored_lower_full_measured(
            make_allocator(&oracle_memory), document.source, document.syntax,
            (litryn_source_id){BENCH_SOURCE_ID}, &oracle_lower_work, &oracle)) ||
        !get_time(&end))
    {
        goto done;
    }
    oracle_ms = elapsed_ms(start, end);
    update_calls_start = storage_memory.calls;
    update_live_start = storage_memory.live_bytes;
    overall_peak_before_update = storage_memory.peak_bytes;
    storage_memory.peak_bytes = update_live_start;
    if (!get_time(&start) ||
        !splice_root(reusable_old, &transition, document.source, target, 1, made, &updated,
                     &update_work) ||
        !get_time(&end))
    {
        goto done;
    }
    update_ms = elapsed_ms(start, end);
    update_peak_excess = storage_memory.peak_bytes - update_live_start;
    if (storage_memory.peak_bytes < overall_peak_before_update)
    {
        storage_memory.peak_bytes = overall_peak_before_update;
    }
    old_and_new_bytes = storage_memory.live_bytes;
    if (!succeeded(litryn_authored_reuse_get_storage_state(updated, reusable_old, &shared_state)))
    {
        goto done;
    }
    if (!get_time(&start) || !succeeded(litryn_authored_result_check(updated)) ||
        !succeeded(litryn_authored_result_check(oracle)) ||
        !succeeded(litryn_authored_result_equal(updated, oracle, &equal)) || !equal ||
        !get_time(&end))
    {
        goto done;
    }
    verification_ms = elapsed_ms(start, end);
    if (!get_time(&start))
    {
        goto done;
    }
    litryn_authored_result_destroy(reusable_old);
    reusable_old = NULL;
    if (!get_time(&end))
    {
        goto done;
    }
    old_destroy_ms = elapsed_ms(start, end);
    current_only_bytes = storage_memory.live_bytes;
    if (!succeeded(litryn_authored_reuse_get_storage_state(updated, NULL, &current_state)))
    {
        goto done;
    }

    printf("paragraphs=%zu source_bytes=%zu cst_nodes=%zu authored_nodes=%zu"
           " flat_bytes=%zu reusable_initial_bytes=%zu old_and_new_bytes=%zu"
           " current_only_bytes=%zu init_ms=%.3f made_lower_ms=%.3f"
           " source_full_frontend_ms=%.3f oracle_full_lower_ms=%.3f storage_update_ms=%.3f"
           " exhaustive_verify_ms=%.3f old_destroy_ms=%.3f update_alloc_calls=%zu"
           " update_allocator_peak_excess=%zu shared_pages=%zu old_only_pages=%zu"
           " shared_sequence_nodes=%zu"
           " current_pages=%zu live_slots=%zu unused_slots=%zu sequence_height=%zu"
           " sequence_nodes=%zu node_map=%zu/%zu name_map=%zu/%zu catalog_map=%zu/%zu"
           " locator_map=%zu/%zu reclaimed_pages=%zu page_high_water=%" PRIu32
           " group_high_water=%" PRIu32 " init",
           paragraph_count, transition.new_length, litryn_syntax_tree_node_count(document.syntax),
           litryn_authored_result_node_count(updated), flat_bytes, reusable_bytes,
           old_and_new_bytes, current_only_bytes, initialization_ms, made_ms, source_frontend_ms,
           oracle_ms, update_ms, verification_ms, old_destroy_ms,
           storage_memory.calls - update_calls_start, update_peak_excess,
           shared_state.shared_semantic_pages,
           old_state.semantic_pages - shared_state.shared_semantic_pages,
           shared_state.shared_sequence_nodes, current_state.semantic_pages,
           current_state.live_node_slots, current_state.unused_node_slots,
           current_state.sequence_height, current_state.sequence_nodes,
           current_state.forward_node_map_nodes, current_state.forward_node_map_depth,
           current_state.forward_name_map_nodes, current_state.forward_name_map_depth,
           current_state.catalog_map_nodes, current_state.catalog_map_depth,
           current_state.locator_map_nodes, current_state.locator_map_depth,
           current_state.domain_pages_reclaimed, current_state.page_id_high_water,
           current_state.origin_group_id_high_water);
    print_work(&initialization_work);
    printf(" update");
    print_work(&update_work);
    printf(" full_old_api_ms=%.3f full_old_cst_records=%zu full_old_semantic_records=%zu"
           " full_oracle_cst_records=%zu full_oracle_semantic_records=%zu\n",
           old_lower_ms, old_lower_work.syntax_metadata_records_visited,
           old_lower_work.semantic_records_produced,
           oracle_lower_work.syntax_metadata_records_visited,
           oracle_lower_work.semantic_records_produced);
    ok = true;

done:
    if (updated != NULL && get_time(&start))
    {
        litryn_authored_result_destroy(updated);
        updated = NULL;
        if (get_time(&end))
        {
            current_destroy_ms = elapsed_ms(start, end);
        }
    }
    litryn_authored_result_destroy(reusable_old);
    litryn_authored_result_destroy(flat_old);
    litryn_authored_result_destroy(made);
    litryn_authored_result_destroy(oracle);
    frontend_destroy(&document);
    litryn_deallocate(litryn_allocator_system(), bytes, byte_length, 1);
    if (ok)
    {
        printf("paragraphs=%zu current_destroy_ms=%.3f storage_alloc_calls_total=%zu"
               " storage_peak_bytes=%zu made_bytes=%zu oracle_bytes=%zu\n",
               paragraph_count, current_destroy_ms, storage_memory.calls, storage_memory.peak_bytes,
               made_memory.peak_bytes, oracle_memory.peak_bytes);
    }
    if (storage_memory.live_bytes != 0 || storage_memory.calls != storage_memory.releases ||
        made_memory.live_bytes != 0 || made_memory.calls != made_memory.releases ||
        oracle_memory.live_bytes != 0 || oracle_memory.calls != oracle_memory.releases)
    {
        fprintf(stderr, "allocator imbalance for %zu paragraphs\n", paragraph_count);
        ok = false;
    }
    return ok;
}

static bool run_deletion_case(size_t paragraph_count, size_t removed_count)
{
    unsigned char *bytes = NULL;
    size_t byte_length = 0;
    size_t removed_bytes;
    frontend document = {0};
    litryn_authored_result *flat = NULL;
    litryn_authored_result *reusable = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_result *made = NULL;
    litryn_authored_result *oracle = NULL;
    counting_allocator storage_memory = {0};
    counting_allocator made_memory = {0};
    counting_allocator oracle_memory = {0};
    litryn_authored_reuse_measurement initialization = {0};
    litryn_authored_reuse_measurement update = {0};
    litryn_authored_reuse_storage_state current_state = {0};
    litryn_text_change change;
    litryn_text_transition transition;
    struct timespec start;
    struct timespec end;
    double update_ms = 0.0;
    double verify_ms = 0.0;
    size_t update_live_start;
    size_t update_calls_start;
    size_t current_only_bytes;
    bool equal = false;
    bool ok = false;
    if (removed_count == 0 || removed_count >= paragraph_count || removed_count > SIZE_MAX / 9 ||
        !make_paragraphs(paragraph_count, &bytes, &byte_length) ||
        !frontend_build(&document, bytes, byte_length) ||
        !succeeded(litryn_authored_lower_full(make_allocator(&storage_memory), document.source,
                                              document.syntax, (litryn_source_id){BENCH_SOURCE_ID},
                                              &flat)) ||
        !succeeded(litryn_authored_reuse_initialize(flat, &reusable, &initialization)))
    {
        goto done;
    }
    removed_bytes = removed_count * 9;
    litryn_authored_result_destroy(flat);
    flat = NULL;
    change = (litryn_text_change){0, removed_bytes, 0};
    transition =
        (litryn_text_transition){1, 2, byte_length, byte_length - removed_bytes, &change, 1};
    {
        const litryn_source_edit source_edit = {0, removed_bytes, NULL, 0};
        if (!succeeded(litryn_source_apply(document.source, 1, &source_edit, 1)) ||
            !frontend_refresh(&document) ||
            !succeeded(litryn_authored_lower_full(make_allocator(&oracle_memory), document.source,
                                                  document.syntax,
                                                  (litryn_source_id){BENCH_SOURCE_ID}, &oracle)))
        {
            goto done;
        }
    }
    if (!lower_made(&document, 0, 0, &made_memory, NULL, &made))
    {
        goto done;
    }
    update_calls_start = storage_memory.calls;
    update_live_start = storage_memory.live_bytes;
    if (!get_time(&start) ||
        !splice_root(reusable, &transition, document.source, 0, removed_count, made, &updated,
                     &update) ||
        !get_time(&end))
    {
        goto done;
    }
    update_ms = elapsed_ms(start, end);
    if (!get_time(&start) || !succeeded(litryn_authored_result_check(updated)) ||
        !succeeded(litryn_authored_result_equal(updated, oracle, &equal)) || !equal ||
        !get_time(&end))
    {
        goto done;
    }
    verify_ms = elapsed_ms(start, end);
    litryn_authored_result_destroy(reusable);
    reusable = NULL;
    current_only_bytes = storage_memory.live_bytes;
    if (!succeeded(litryn_authored_reuse_get_storage_state(updated, NULL, &current_state)))
    {
        goto done;
    }
    printf("deletion paragraphs=%zu removed=%zu removed_bytes=%zu authored_nodes=%zu"
           " storage_update_ms=%.3f exhaustive_verify_ms=%.3f update_alloc_calls=%zu"
           " update_live_start=%zu current_only_bytes=%zu current_pages=%zu unused_slots=%zu"
           " map_nodes=%zu/%zu/%zu/%zu map_depths=%zu/%zu/%zu/%zu reclaimed_pages=%zu"
           " page_high_water=%" PRIu32 " group_high_water=%" PRIu32 " init",
           paragraph_count, removed_count, removed_bytes,
           litryn_authored_result_node_count(updated), update_ms, verify_ms,
           storage_memory.calls - update_calls_start, update_live_start, current_only_bytes,
           current_state.semantic_pages, current_state.unused_node_slots,
           current_state.forward_node_map_nodes, current_state.forward_name_map_nodes,
           current_state.catalog_map_nodes, current_state.locator_map_nodes,
           current_state.forward_node_map_depth, current_state.forward_name_map_depth,
           current_state.catalog_map_depth, current_state.locator_map_depth,
           current_state.domain_pages_reclaimed, current_state.page_id_high_water,
           current_state.origin_group_id_high_water);
    print_work(&initialization);
    printf(" update");
    print_work(&update);
    printf("\n");
    ok = true;

done:
    litryn_authored_result_destroy(updated);
    litryn_authored_result_destroy(reusable);
    litryn_authored_result_destroy(flat);
    litryn_authored_result_destroy(made);
    litryn_authored_result_destroy(oracle);
    frontend_destroy(&document);
    litryn_deallocate(litryn_allocator_system(), bytes, byte_length, 1);
    if (storage_memory.live_bytes != 0 || storage_memory.calls != storage_memory.releases ||
        made_memory.live_bytes != 0 || made_memory.calls != made_memory.releases ||
        oracle_memory.live_bytes != 0 || oracle_memory.calls != oracle_memory.releases)
    {
        fprintf(stderr, "allocator imbalance for %zu/%zu deletion case\n", paragraph_count,
                removed_count);
        ok = false;
    }
    return ok;
}

static bool run_multi_page_import_case(size_t binding_count)
{
    static const char old_bytes[] = "Small.";
    unsigned char *replacement = NULL;
    size_t replacement_length = 0;
    frontend document = {0};
    litryn_authored_result *flat = NULL;
    litryn_authored_result *reusable = NULL;
    litryn_authored_result *made = NULL;
    litryn_authored_result *updated = NULL;
    litryn_authored_result *oracle = NULL;
    counting_allocator storage_memory = {0};
    counting_allocator made_memory = {0};
    counting_allocator oracle_memory = {0};
    litryn_authored_reuse_measurement initialization = {0};
    litryn_authored_reuse_measurement update = {0};
    litryn_authored_reuse_storage_state current_state = {0};
    litryn_text_change change;
    litryn_text_transition transition;
    struct timespec start;
    struct timespec end;
    double made_ms = 0.0;
    double update_ms = 0.0;
    double oracle_ms = 0.0;
    double verification_ms = 0.0;
    size_t update_calls_start;
    size_t update_live_start;
    bool equal = false;
    bool ok = false;
    if (!make_construct(binding_count, &replacement, &replacement_length) ||
        !frontend_build(&document, old_bytes, sizeof(old_bytes) - 1) ||
        !succeeded(litryn_authored_lower_full(make_allocator(&storage_memory), document.source,
                                              document.syntax, (litryn_source_id){BENCH_SOURCE_ID},
                                              &flat)) ||
        !succeeded(litryn_authored_reuse_initialize(flat, &reusable, &initialization)))
    {
        goto done;
    }
    litryn_authored_result_destroy(flat);
    flat = NULL;
    change = (litryn_text_change){0, sizeof(old_bytes) - 1, replacement_length};
    transition =
        (litryn_text_transition){1, 2, sizeof(old_bytes) - 1, replacement_length, &change, 1};
    {
        const litryn_source_edit source_edit = {0, sizeof(old_bytes) - 1, replacement,
                                                replacement_length};
        if (!succeeded(litryn_source_apply(document.source, 1, &source_edit, 1)) ||
            !frontend_refresh(&document) || !get_time(&start) ||
            !succeeded(litryn_authored_lower_full(make_allocator(&oracle_memory), document.source,
                                                  document.syntax,
                                                  (litryn_source_id){BENCH_SOURCE_ID}, &oracle)) ||
            !get_time(&end))
        {
            goto done;
        }
    }
    oracle_ms = elapsed_ms(start, end);
    if (!get_time(&start) ||
        !lower_made(&document, 0, replacement_length, &made_memory, NULL, &made) || !get_time(&end))
    {
        goto done;
    }
    made_ms = elapsed_ms(start, end);
    update_calls_start = storage_memory.calls;
    update_live_start = storage_memory.live_bytes;
    if (!get_time(&start) ||
        !splice_root(reusable, &transition, document.source, 0, 1, made, &updated, &update) ||
        !get_time(&end))
    {
        goto done;
    }
    update_ms = elapsed_ms(start, end);
    if (!get_time(&start) || !succeeded(litryn_authored_result_check(updated)) ||
        !succeeded(litryn_authored_result_equal(updated, oracle, &equal)) || !equal ||
        !get_time(&end) ||
        !succeeded(litryn_authored_reuse_get_storage_state(updated, NULL, &current_state)))
    {
        goto done;
    }
    verification_ms = elapsed_ms(start, end);
    printf("multi_page_import bindings=%zu source_bytes=%zu authored_nodes=%zu"
           " made_lower_ms=%.3f oracle_full_lower_ms=%.3f storage_update_ms=%.3f"
           " exhaustive_verify_ms=%.3f update_alloc_calls=%zu update_live_start=%zu"
           " old_and_new_bytes=%zu current_pages=%zu unused_slots=%zu init",
           binding_count, replacement_length, litryn_authored_result_node_count(updated), made_ms,
           oracle_ms, update_ms, verification_ms, storage_memory.calls - update_calls_start,
           update_live_start, storage_memory.live_bytes, current_state.semantic_pages,
           current_state.unused_node_slots);
    print_work(&initialization);
    printf(" update");
    print_work(&update);
    printf("\n");
    ok = true;

done:
    litryn_authored_result_destroy(updated);
    litryn_authored_result_destroy(reusable);
    litryn_authored_result_destroy(flat);
    litryn_authored_result_destroy(made);
    litryn_authored_result_destroy(oracle);
    frontend_destroy(&document);
    litryn_deallocate(litryn_allocator_system(), replacement, replacement_length, 1);
    if (storage_memory.live_bytes != 0 || storage_memory.calls != storage_memory.releases ||
        made_memory.live_bytes != 0 || made_memory.calls != made_memory.releases ||
        oracle_memory.live_bytes != 0 || oracle_memory.calls != oracle_memory.releases)
    {
        fprintf(stderr, "allocator imbalance for %zu-binding multi-page case\n", binding_count);
        ok = false;
    }
    return ok;
}

int main(int argc, char **argv)
{
    static const size_t default_sizes[] = {1000, 8000, 32000};
    size_t only_size = 0;
    if (argc > 2)
    {
        fprintf(stderr, "usage: %s [paragraph-count]\n", argv[0]);
        return 2;
    }
    if (argc == 2)
    {
        char *end = NULL;
        uintmax_t parsed = strtoumax(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || parsed == 0 || parsed > 99999)
        {
            fprintf(stderr, "invalid paragraph count: %s\n", argv[1]);
            return 2;
        }
        only_size = (size_t)parsed;
    }
    printf("Litryn %s private authored reuse proof\n", litryn_version_string());
    printf("Timing uses C17 timespec_get(TIME_UTC), a wall clock that may be adjusted;"
           " it is neither guaranteed monotonic nor CPU time. Storage-update timing excludes"
           " lowering what the edit made, full frontend work, full oracle lowering, exhaustive "
           "checking,"
           " comparison, reporting scans, and destruction.\n");
    if (only_size != 0)
    {
        return run_case(only_size) ? 0 : 1;
    }
    for (size_t i = 0; i < sizeof(default_sizes) / sizeof(default_sizes[0]); ++i)
    {
        if (!run_case(default_sizes[i]))
        {
            return 1;
        }
    }
    if (!run_deletion_case(2048, 16) || !run_deletion_case(2048, 128) ||
        !run_deletion_case(2048, 512) || !run_multi_page_import_case(180))
    {
        return 1;
    }
    return 0;
}
