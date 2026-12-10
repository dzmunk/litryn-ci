/* Source-selection publication workload for the authored-edit benchmark.
 * Uses the real planner; setup and independent full oracles are outside timing. */
#ifndef LITRYN_WRAPPER_PUBLICATION_BENCH_H
#define LITRYN_WRAPPER_PUBLICATION_BENCH_H

#include "editor_caret.h"
#include "editor_view_persistent.h"
#include "test_editor_view_check.h"
#include "test_inline_format.h"
#include "test_syntax_check.h"

static bool run_wrapper_publication(size_t unrelated, bool configured_root, size_t operation,
                                    size_t kind, size_t text_padding, size_t siblings)
{
    /* Independent spellings/kinds: do not derive benchmark expectations from production. */
    static const char *const openings[] = {"\\strong{", "\\emph{"};
    static const litryn_authored_wrapper_kind kinds[] = {LITRYN_AUTHORED_WRAPPER_STRONG,
                                                         LITRYN_AUTHORED_WRAPPER_EMPHASIS};
    char wrapped[96];
    snprintf(wrapped, sizeof(wrapped), "Some %simportant} text.\n\n", openings[kind]);
    const char *base_affected = operation == 0 ? "Some important text.\n\n" : wrapped;
    const char *base_replacement = operation == 0 ? wrapped : "Some important text.\n\n";
    /* Two independent affected-owner dimensions. Inline siblings must not grow
     * the selected Text domain; literal padding deliberately does. */
    const char *sibling = "\\emph{neighbor}";
    const size_t extra = text_padding + siblings * strlen(sibling);
    char *affected = malloc(strlen(base_affected) + extra + 1);
    char *replacement = malloc(strlen(base_replacement) + extra + 1);
    CHECK(affected != NULL && replacement != NULL);
    char *destinations[] = {affected, replacement};
    const char *bases[] = {base_affected, base_replacement};
    for (size_t d = 0; d < 2; ++d)
    {
        size_t used = strlen(bases[d]) - 2;
        memcpy(destinations[d], bases[d], used);
        memset(destinations[d] + used, 'x', text_padding);
        used += text_padding;
        for (size_t i = 0; i < siblings; ++i)
        {
            memcpy(destinations[d] + used, sibling, strlen(sibling));
            used += strlen(sibling);
        }
        memcpy(destinations[d] + used, "\n\n", 3);
    }
    const size_t owner_bound = 128 + extra * 32;
    const char *word = "important";
    const char *shell = configured_root ? "-- outside\n\\document\n()  \n" : "";
    const char *closer = configured_root ? "\n\n-- outside\n" : "";
    const char *neighbor = "Unchanged text.\n\n";
    const char *tail = "Tail.\n\n";
    const size_t capacity = unrelated * 32 + 256 + extra;
    char *bytes = malloc(capacity);
    char *expected = malloc(capacity);
    CHECK(bytes != NULL && expected != NULL);
    size_t length = (size_t)snprintf(bytes, capacity, "%s", shell);
    const size_t prefix = unrelated / 2;
    for (size_t i = 0; i < prefix; ++i)
        length += (size_t)snprintf(bytes + length, capacity - length, "%s", neighbor);
    const size_t owner_start = length;
    length += (size_t)snprintf(bytes + length, capacity - length, "%s", affected);
    length += (size_t)snprintf(bytes + length, capacity - length, "%s", tail);
    for (size_t i = prefix; i < unrelated; ++i)
        length += (size_t)snprintf(bytes + length, capacity - length, "%s", neighbor);
    length += (size_t)snprintf(bytes + length, capacity - length, "%s", closer);
    memcpy(expected, bytes, owner_start);
    memcpy(expected + owner_start, replacement, strlen(replacement));
    const size_t suffix = owner_start + strlen(affected);
    memcpy(expected + owner_start + strlen(replacement), bytes + suffix, length - suffix);
    const size_t expected_length = owner_start + strlen(replacement) + length - suffix;
    const size_t selection = owner_start + (size_t)(strstr(affected, word) - affected);
    counting_allocator counter = {0};
    const litryn_allocator allocator = make_allocator(&counter);
    litryn_source *source = NULL;
    litryn_token_stream *tokens = NULL;
    litryn_syntax_tree *syntax = NULL;
    litryn_authored_result *old_result = NULL;
    litryn_authored_result *new_result = NULL;
    litryn_authored_sidecar *old_sidecar = NULL;
    litryn_authored_sidecar *new_sidecar = NULL;
    litryn_editor_view *full = NULL;
    litryn_editor_view *old = NULL;
    litryn_editor_view *next = NULL;
    REQUIRE(litryn_source_create(allocator, bytes, length, &source));
    REQUIRE(litryn_token_stream_create(allocator, &tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &syntax));
    REQUIRE(litryn_token_stream_lex(tokens, source, 1));
    REQUIRE(litryn_syntax_tree_parse(syntax, source, tokens, 1));
    REQUIRE(litryn_authored_update_initialize(allocator, source, syntax,
                                              (litryn_source_id){BENCH_SOURCE_ID}, &old_result,
                                              &old_sidecar, NULL));
    litryn_editor_view_request view_request = {.source = source,
                                               .syntax = syntax,
                                               .result = old_result,
                                               .source_id = {BENCH_SOURCE_ID},
                                               .expected_revision = 1,
                                               .expected_length = length};
    REQUIRE(litryn_editor_view_create(allocator, &view_request, &full));
    litryn_editor_view_preparation_measurement prep;
    REQUIRE(litryn_editor_view_prepare_persistent(allocator, full, &view_request, &old, &prep));
    CHECK(prep.disposition == LITRYN_EDITOR_VIEW_PREPARED);
    litryn_authored_handle text;
    CHECK(find_text(old_result, selection, &text));
    size_t fragment_count;
    litryn_authored_text_fragment fragment;
    REQUIRE(litryn_authored_result_text_fragment_count(old_result, text, &fragment_count));
    REQUIRE(litryn_authored_result_text_fragment(old_result, text, 0, &fragment));
    CHECK(fragment_count == 1 && fragment.kind == LITRYN_AUTHORED_TEXT_LITERAL_BYTES);
    const size_t text_bytes = fragment.origin.length;
    CHECK(text_bytes == (operation == 0 ? 20u + text_padding : 9u));
    /* The prepared view independently confirms all siblings share this owner. */
    litryn_editor_view_block selected_block;
    REQUIRE(litryn_editor_view_block_at(old, prefix, &selected_block));
    CHECK(selected_block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH &&
          selected_block.has_whole_origin &&
          selected_block.run_count == siblings + (operation == 0 ? 1u : 3u) &&
          selected_block.whole_origin.start == owner_start &&
          selected_block.whole_origin.length == strlen(affected) - 1);
    litryn_authored_inline_format_request request = {
        .source = source,
        .syntax = syntax,
        .result = old_result,
        .source_id = {BENCH_SOURCE_ID},
        .expected_revision = 1,
        .expected_length = length,
        .text = text,
        .selection = {.start = selection,
                      .length = strlen(word),
                      .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                      .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS},
        .state =
            operation == 0 ? LITRYN_AUTHORED_EDIT_WRAPPER_ON : LITRYN_AUTHORED_EDIT_WRAPPER_OFF};
    litryn_editor_selection_range initial_range;
    litryn_editor_selection_disposition initial_disposition;
    litryn_editor_selection_reason initial_reason;
    const litryn_authored_edit_post_selection initial_selection = {
        .source_id = {BENCH_SOURCE_ID},
        .revision = 1,
        .start = selection,
        .length = strlen(word),
        .start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
        .end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    REQUIRE(litryn_editor_selection_map_range(old, old_result, source, length, initial_selection,
                                              &initial_disposition, &initial_reason, &initial_range,
                                              NULL));
    CHECK(initial_disposition == LITRYN_EDITOR_SELECTION_MAPPED);
    /* Measure satisfied intent separately: no source or derived publication. */
    litryn_authored_inline_format_request noop_request = request;
    noop_request.state =
        operation == 0 ? LITRYN_AUTHORED_EDIT_WRAPPER_OFF : LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    litryn_authored_text_edit_plan *noop_plan = NULL;
    litryn_authored_edit_disposition noop_disposition;
    litryn_authored_edit_capability noop_capability;
    litryn_authored_edit_measurement noop_measurement;
    REQUIRE(test_inline_format_plan_create(allocator, kinds[kind], &noop_request, &noop_plan,
                                           &noop_disposition, &noop_capability, &noop_measurement));
    CHECK(noop_disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          noop_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
          litryn_authored_text_edit_plan_edit_count(noop_plan) == 0);
    litryn_authored_edit_post_selection noop_post;
    REQUIRE(litryn_authored_text_edit_plan_post_selection(noop_plan, &noop_post));
    CHECK(noop_post.start == selection && noop_post.length == strlen(word) &&
          noop_post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
          noop_post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS && noop_post.revision == 1);
    bool noop_changed = true;
    REQUIRE(litryn_authored_text_edit_plan_apply(noop_plan, source, &noop_changed));
    CHECK(!noop_changed && litryn_source_revision(source) == 1);
    litryn_authored_text_edit_plan_destroy(noop_plan);
    struct timespec start;
    struct timespec end;
    CHECK(time_now(&start));
    litryn_editor_selection_range resolved;
    litryn_editor_selection_measurement resolution;
    REQUIRE(litryn_editor_selection_resolve_display(
        old, old_result, source, (litryn_source_id){BENCH_SOURCE_ID}, 1, length,
        (litryn_editor_visual_range){.start = initial_range.endpoints[0].target,
                                     .end = initial_range.endpoints[1].target},
        &initial_disposition, &resolved, &resolution));
    CHECK(initial_disposition == LITRYN_EDITOR_SELECTION_MAPPED &&
          resolved.selection.start == selection && resolved.selection.length == strlen(word));
    bool same_text;
    REQUIRE(litryn_editor_selection_same_text(&resolved, &same_text, &resolution.extent));
    CHECK(same_text);
    CHECK(resolution.endpoints[0].query.queries == 1 &&
          resolution.endpoints[1].query.queries == 1 &&
          resolution.endpoints[0].query.literal_bytes_inspected < 64 + text_padding &&
          resolution.endpoints[1].query.literal_bytes_inspected < 64 + text_padding &&
          resolution.endpoints[0].block_records_probed + resolution.extent.block_records_probed ==
              1 &&
          resolution.endpoints[0].run_records_probed + resolution.extent.run_records_probed == 2 &&
          resolution.endpoints[0].caret_maps_built == 0 &&
          resolution.endpoints[1].caret_maps_built == 0 && resolution.extent.query.queries == 0 &&
          resolution.extent.caret_maps_built == 0 && resolution.extent.query.allocation_calls == 0);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement planning;
    struct timespec plan_start;
    struct timespec plan_end;
    CHECK(time_now(&plan_start));
    REQUIRE(test_inline_format_plan_create(allocator, kinds[kind], &request, &plan, &disposition,
                                           &capability, &planning));
    CHECK(time_now(&plan_end));
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && planning.allocation_calls == 3 &&
          noop_measurement.allocation_calls == 3);
    const size_t boundary_bytes = operation == 0 ? 0 : strlen(openings[kind]) + 1;
    /* The two prospective joins and retained command/Content attachment gaps. Arguments and
     * inputs attach only by adjacency, so a new closer has no retained suffix gap to scan. */
    const size_t join_bytes = 4;
    const size_t command_bytes = operation == 0 ? 0 : 3;
    const size_t comment_bytes = operation == 0 ? 0 : 2;
    /* The `\\-` and comment checks read the byte before each edit twice, and the byte after
     * each inserted delimiter. */
    const size_t check_bytes = 4;
    CHECK(planning.context_bytes_inspected == text_bytes + boundary_bytes + join_bytes +
                                                  check_bytes + command_bytes + comment_bytes +
                                                  (operation == 0 ? 2 : 0) &&
          noop_measurement.context_bytes_inspected == text_bytes + boundary_bytes);
    CHECK(planning.source_bytes_copied == text_bytes + boundary_bytes + join_bytes + check_bytes &&
          planning.source_bytes_compared == 0 &&
          noop_measurement.source_bytes_copied == noop_measurement.context_bytes_inspected &&
          noop_measurement.source_bytes_compared == 0);
    litryn_authored_edit_post_selection post;
    litryn_text_transition transition;
    REQUIRE(litryn_authored_text_edit_plan_post_selection(plan, &post));
    REQUIRE(litryn_authored_text_edit_plan_transition(plan, &transition));
    CHECK(transition.count == 2);
    const size_t opening_length = strlen(openings[kind]);
    const litryn_text_change first_change = transition.changes[0];
    const litryn_text_change last_change = transition.changes[1];
    CHECK(first_change.old_start == (operation == 0 ? selection : selection - opening_length) &&
          first_change.old_length == (operation == 0 ? 0 : opening_length) &&
          first_change.new_length == (operation == 0 ? opening_length : 0) &&
          last_change.old_start == selection + strlen(word) &&
          last_change.old_length == (operation == 0 ? 0 : 1u) &&
          last_change.new_length == (operation == 0 ? 1u : 0));
    bool changed;
    REQUIRE(litryn_authored_text_edit_plan_apply(plan, source, &changed));
    CHECK(changed);
    REQUIRE(litryn_token_stream_update(tokens, source, &transition));
    litryn_syntax_evidence *evidence = NULL;
    REQUIRE(litryn_syntax_tree_update_evidenced(syntax, source, tokens, &transition, &evidence));
    litryn_authored_update_measurement authored;
    litryn_authored_presentation_measurement proof;
    litryn_authored_presentation_certificate *certificate = NULL;
    REQUIRE(litryn_authored_update_with_presentation(
        old_result, old_sidecar, source, syntax, (litryn_source_id){BENCH_SOURCE_ID}, &transition,
        evidence, plan, &new_result, &new_sidecar, &certificate, &authored, &proof));
    view_request.result = new_result;
    view_request.expected_revision = 2;
    view_request.expected_length = litryn_source_length(source);
    litryn_editor_view_update_measurement publication;
    REQUIRE(litryn_editor_view_update_persistent(allocator, old, &view_request, certificate, &next,
                                                 &publication));
    litryn_editor_selection_range mapped;
    litryn_editor_selection_disposition mapped_disposition;
    litryn_editor_selection_reason mapped_reason;
    litryn_editor_selection_measurement mapping;
    REQUIRE(litryn_editor_selection_map_range(
        next, new_result, source, view_request.expected_length, post, &mapped_disposition,
        &mapped_reason, &mapped, &mapping));
    CHECK(mapped_disposition == LITRYN_EDITOR_SELECTION_MAPPED &&
          mapped_reason == LITRYN_EDITOR_SELECTION_NONE);
    const litryn_editor_caret_location_measurement *query = mapping.endpoints;
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(mapped.endpoints[i].source.position == post.start + (i == 0 ? 0 : post.length) &&
              mapped.endpoints[i].source.affinity ==
                  (i == 0 ? post.start_affinity : post.end_affinity) &&
              query[i].query.queries == 1 &&
              query[i].query.literal_bytes_inspected < 64 + text_padding &&
              query[i].run_records_probed < 16 && query[i].block_records_probed < 8 &&
              query[i].query.allocation_calls == 0);
    }
    CHECK(proof.payload_bytes_inspected == (operation == 0 ? opening_length + 1 : 0));
    CHECK(time_now(&end));
    CHECK(
        authored.reason == LITRYN_AUTHORED_UPDATE_LOCAL && authored.full_lower_calls == 0 &&
        authored.reusable_initializations == 0 && authored.old_children == 1 &&
        authored.new_children == 1 && proof.disposition == LITRYN_AUTHORED_PRESENTATION_CERTIFIED &&
        publication.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE && publication.owners_rebuilt == 1 &&
        publication.profile_projections_attempted == 1 && publication.payload_pages_allocated == 1);
    CHECK(tokens->stats.bytes < owner_bound && syntax->stats.bytes < owner_bound &&
          planning.context_bytes_inspected < owner_bound &&
          planning.authored_records_inspected < 16 &&
          authored.lowering.syntax_metadata_records_visited < owner_bound &&
          authored.storage.semantic_records_copied_or_created < owner_bound &&
          authored.storage.origin_records_created < owner_bound && proof.owner_queries <= 24 &&
          publication.origins_relativized < 32 + extra * 32 &&
          publication.directory_nodes_visited < 32 * (prep.directory_height + 1));
    size_t logarithm = 1;
    for (size_t n = unrelated + 2; n > 1; n /= 2)
        ++logarithm;
    const litryn_authored_reuse_measurement storage = authored.storage;
    CHECK(authored.eligibility_records < 50 + extra * 32 &&
          storage.semantic_pages_imported <= 2 + extra * 32 && storage.semantic_pages_shared > 0 &&
          storage.origin_locators_changed < 10 + extra * 32 &&
          storage.dense_holes_inspected < 50 + extra * 32 &&
          storage.dense_tail_candidates_inspected < 100 + extra * 32 &&
          storage.placement_rebase_items == 0 &&
          storage.validation_records_visited < 100 + extra * 32 &&
          storage.validation_relations_visited < 200 + extra * 32 &&
          storage.validation_boundaries_visited < 100 + extra * 32 &&
          storage.mapping_path_nodes_created < 1024 * logarithm + extra * 128 &&
          storage.sequence_items_created < 128 * logarithm + extra * 128 &&
          storage.sequence_nodes_created < 32 * logarithm + extra * 128 &&
          storage.origin_placement_paths_created < 32 * logarithm + extra * 128 &&
          storage.validation_summaries_visited < 1024 * logarithm + extra * 128);
    CHECK(query[0].directory_nodes_probed <= prep.directory_height + 2 &&
          query[1].directory_nodes_probed <= prep.directory_height + 2 &&
          query[0].caret_maps_built == 0 && query[1].caret_maps_built == 0);
    litryn_editor_view_sharing_audit sharing;
    REQUIRE(litryn_editor_view_test_sharing(old, next, &sharing));
    CHECK(sharing.shared_owners == unrelated + 1 + (configured_root ? 1u : 0u) &&
          litryn_editor_view_block_count(next) == unrelated + 2);
    REQUIRE(litryn_source_copy(source, 2, 0, expected_length, bytes));
    CHECK(view_request.expected_length == expected_length &&
          memcmp(bytes, expected, expected_length) == 0);
    litryn_token_stream *cold_tokens = NULL;
    litryn_syntax_tree *cold_syntax = NULL;
    litryn_authored_result *cold_result = NULL;
    litryn_editor_view *cold_view = NULL;
    REQUIRE(litryn_token_stream_create(allocator, &cold_tokens));
    REQUIRE(litryn_syntax_tree_create(allocator, &cold_syntax));
    REQUIRE(litryn_token_stream_lex(cold_tokens, source, 2));
    REQUIRE(litryn_syntax_tree_parse(cold_syntax, source, cold_tokens, 2));
    CHECK(test_syntax_equal(syntax, cold_syntax));
    CHECK(litryn_token_stream_count(tokens) == litryn_token_stream_count(cold_tokens));
    for (size_t i = 0; i < litryn_token_stream_count(tokens); ++i)
    {
        litryn_token a;
        litryn_token b;
        REQUIRE(litryn_token_stream_get(tokens, i, &a));
        REQUIRE(litryn_token_stream_get(cold_tokens, i, &b));
        CHECK(a.kind == b.kind && a.punctuation == b.punctuation && a.start == b.start &&
              a.length == b.length);
    }
    REQUIRE(
        litryn_authored_lower_full(allocator, source, cold_syntax, post.source_id, &cold_result));
    bool equal;
    REQUIRE(litryn_authored_result_equal(new_result, cold_result, &equal));
    CHECK(equal);
    view_request.syntax = cold_syntax;
    view_request.result = cold_result;
    REQUIRE(litryn_editor_view_create(allocator, &view_request, &cold_view));
    CHECK(editor_views_equal(cold_view, next, cold_result, new_result, source, post.source_id));
    litryn_editor_selection_range cold_mapping;
    REQUIRE(litryn_editor_selection_map_range(cold_view, cold_result, source, expected_length, post,
                                              &mapped_disposition, &mapped_reason, &cold_mapping,
                                              NULL));
    CHECK(mapped_disposition == LITRYN_EDITOR_SELECTION_MAPPED);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(cold_mapping.endpoints[i].target.index == mapped.endpoints[i].target.index &&
              cold_mapping.endpoints[i].target.display_byte_offset ==
                  mapped.endpoints[i].target.display_byte_offset &&
              cold_mapping.endpoints[i].source.affinity == mapped.endpoints[i].source.affinity);
    }
    printf("wrapper-publication owners=%zu configuration=%s kind=%zu operation=%zu ms=%.6f "
           "changes=2 lex=%zu "
           "parse=%zu plan_context=%zu imported=%zu origins=%zu proof_bytes=%zu proof_owners=%zu "
           "view_owners=%zu pages=%zu shared=%zu path=%zu height=%zu endpoint_queries=%zu "
           "endpoint_bytes=%zu endpoint_directory=%zu endpoint_blocks=%zu endpoint_runs=%zu "
           "endpoint_maps=%zu endpoint_allocations=%zu visual_queries=2 visual_bytes=%zu "
           "plan_allocations=%zu plan_allocated_bytes=%zu plan_source_copies=%zu "
           "plan_insert_bytes=%zu plan_compared=%zu "
           "noop_allocations=%zu noop_allocated_bytes=%zu noop_source_copies=%zu noop_context=%zu "
           "noop_compared=%zu "
           "text_bytes=%zu paragraph_bytes=%zu text_padding=%zu siblings=%zu "
           "plan_boundary_bytes=%zu noop_boundary_bytes=%zu plan_ms=%.6f\n",
           unrelated, configured_root ? "explicit" : "implicit", kind, operation,
           elapsed_ms(start, end), tokens->stats.bytes, syntax->stats.bytes,
           planning.context_bytes_inspected, authored.storage.semantic_records_copied_or_created,
           authored.storage.origin_records_created, proof.payload_bytes_inspected,
           proof.owner_queries, publication.owners_rebuilt, publication.payload_pages_allocated,
           sharing.shared_owners, publication.directory_nodes_visited, prep.directory_height,
           query[0].query.queries + query[1].query.queries,
           query[0].query.literal_bytes_inspected + query[1].query.literal_bytes_inspected,
           query[0].directory_nodes_probed + query[1].directory_nodes_probed,
           query[0].block_records_probed + query[1].block_records_probed,
           query[0].run_records_probed + query[1].run_records_probed,
           query[0].caret_maps_built + query[1].caret_maps_built,
           query[0].query.allocation_calls + query[1].query.allocation_calls,
           resolution.endpoints[0].query.literal_bytes_inspected +
               resolution.endpoints[1].query.literal_bytes_inspected,
           planning.allocation_calls, planning.allocated_bytes, planning.source_bytes_copied,
           planning.emitted_insert_bytes, planning.source_bytes_compared,
           noop_measurement.allocation_calls, noop_measurement.allocated_bytes,
           noop_measurement.source_bytes_copied, noop_measurement.context_bytes_inspected,
           noop_measurement.source_bytes_compared, text_bytes, selected_block.whole_origin.length,
           text_padding, siblings, planning.context_bytes_inspected - text_bytes,
           noop_measurement.context_bytes_inspected - text_bytes, elapsed_ms(plan_start, plan_end));
    litryn_editor_view_destroy(cold_view);
    litryn_authored_result_destroy(cold_result);
    litryn_syntax_tree_destroy(cold_syntax);
    litryn_token_stream_destroy(cold_tokens);
    litryn_editor_view_destroy(next);
    litryn_editor_view_destroy(old);
    litryn_editor_view_destroy(full);
    litryn_authored_presentation_certificate_destroy(certificate);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_text_edit_plan_destroy(plan);
    litryn_authored_sidecar_destroy(new_sidecar);
    litryn_authored_sidecar_destroy(old_sidecar);
    litryn_authored_result_destroy(new_result);
    litryn_authored_result_destroy(old_result);
    litryn_syntax_tree_destroy(syntax);
    litryn_token_stream_destroy(tokens);
    litryn_source_destroy(source);
    free(affected);
    free(replacement);
    free(expected);
    free(bytes);
    CHECK(counter.live_bytes == 0 && counter.calls == counter.releases);
    return true;
}

static bool wrapper_publication_matrix(bool smoke)
{
    puts("Wrapper interval includes finalized range mapping, both endpoint queries and association "
         "checks; only initial selection discovery is setup.");
    const size_t sizes[] = {10, 100, 1000, 10000};
    for (size_t i = 0; i < (smoke ? 2u : 4u); ++i)
        for (size_t body = 0; body < 2; ++body)
            for (size_t operation = 0; operation < 2; ++operation)
                for (size_t kind = 0; kind < 2; ++kind)
                    if (!run_wrapper_publication(sizes[i], body != 0, operation, kind, 0, 0))
                        return false;
    return true;
}

/* Large selected domains and same-Paragraph siblings stay outside default CTest. */
static bool wrapper_domain_matrix(void)
{
    const size_t text_sizes[] = {32, 4096, 65536};
    const size_t sibling_counts[] = {1, 64, 1024};
    for (size_t i = 0; i < 3; ++i)
        for (size_t body = 0; body < 2; ++body)
            for (size_t kind = 0; kind < 2; ++kind)
            {
                if (!run_wrapper_publication(10, body != 0, 0, kind, text_sizes[i], 0))
                    return false;
                for (size_t operation = 0; operation < 2; ++operation)
                    if (!run_wrapper_publication(10, body != 0, operation, kind, 0,
                                                 sibling_counts[i]))
                        return false;
            }
    return true;
}
#endif
