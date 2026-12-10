#ifndef LITRYN_DELETION_PUBLICATION_WITNESS_H
#define LITRYN_DELETION_PUBLICATION_WITNESS_H

#include "neutral_deletion_facts.h"

static bool deletion_wrong_affinity_control;
static bool deletion_conservative_parser;

/* Deletion publication regression with cold full-view witnesses. Reuses this TU's fixtures and
 * full-view oracle. It deliberately audits ALL locators; none of this is a production certificate.
 */
static bool witness_owner(const litryn_authored_result *result, size_t index,
                          litryn_authored_handle *owner, litryn_authored_origin *envelope,
                          litryn_authored_kind *kind)
{
    litryn_authored_handle body;
    litryn_authored_node_info info;
    CHECK(litryn_authored_result_child(result, litryn_authored_result_root(result), 0, &body) ==
          LITRYN_OK);
    CHECK(litryn_authored_result_child(result, body, index, owner) == LITRYN_OK);
    CHECK(litryn_authored_result_node(result, *owner, &info) == LITRYN_OK);
    *kind = info.kind;
    for (size_t i = 0; i < info.origin_count; ++i)
    {
        CHECK(litryn_authored_result_origin(result, *owner, i, envelope) == LITRYN_OK);
        if (envelope->role == LITRYN_AUTHORED_ORIGIN_WHOLE)
        {
            return true;
        }
    }
    return false;
}

static void witness_hex(const void *data, size_t length)
{
    const unsigned char *bytes = data;
    putchar('"');
    for (size_t i = 0; i < length; ++i)
    {
        printf("%02x", (unsigned int)bytes[i]);
    }
    putchar('"');
}

static bool deletion_publication_row(const char *name, const char *before, const char *after,
                                     size_t start, size_t end, bool backward, bool expect_local)
{
    fixture f;
    CHECK(build(&f, before, strlen(before), true, true));
    f.syntax->test_disable_neutral = deletion_conservative_parser;
    litryn_editor_view *prepared = NULL;
    litryn_editor_view_preparation_measurement preparation;
    CHECK(prepare(&f, litryn_allocator_system(), &prepared, &preparation));
    const size_t position = backward ? end : start;
    const litryn_u64 revision = litryn_source_revision(f.source);
    litryn_editor_visual_target target = {0};
    litryn_editor_caret_location_disposition located;
    litryn_editor_caret_location_reason reason;
    litryn_authored_edit_caret caret = {
        {SOURCE_ID}, revision, position, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS};
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), prepared, f.source,
                                            (litryn_source_id){SOURCE_ID}, revision, strlen(before),
                                            caret, &located, &reason, &target, NULL) == LITRYN_OK);
    if (located != LITRYN_EDITOR_CARET_LOCATION_FOUND)
    {
        /* Test fixture chooses an actual existing run-start target. This is not
         * the command's post-caret or a production locator fallback. */
        caret.affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
        CHECK(litryn_editor_caret_locate_source(
                  litryn_allocator_system(), prepared, f.source, (litryn_source_id){SOURCE_ID},
                  revision, strlen(before), caret, &located, &reason, &target, NULL) == LITRYN_OK);
    }
    CHECK(located == LITRYN_EDITOR_CARET_LOCATION_FOUND);
    litryn_editor_action_request action = {.source = f.source,
                                           .syntax = f.syntax,
                                           .result = f.authored,
                                           .view = prepared,
                                           .source_id = {SOURCE_ID},
                                           .expected_revision = revision,
                                           .expected_length = strlen(before),
                                           .target = target,
                                           .kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                                            : LITRYN_EDITOR_ACTION_DELETE_FORWARD};
    litryn_authored_text_edit_plan *edit = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_editor_action_capability capability;
    litryn_authored_edit_capability edit_capability;
    litryn_editor_action_resolution resolution;
    CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &action, &edit, &disposition,
                                           &capability, &edit_capability, &resolution,
                                           NULL) == LITRYN_OK);
    if (disposition != LITRYN_AUTHORED_EDIT_PREPARED)
    {
        fprintf(stderr, "witness %s rejected: %d/%d\n", name, (int)capability,
                (int)edit_capability);
    }
    CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED && edit != NULL);
    litryn_text_transition transition;
    litryn_authored_edit_caret post;
    CHECK(litryn_authored_text_edit_plan_transition(edit, &transition) == LITRYN_OK);
    CHECK(litryn_authored_text_edit_plan_caret(edit, &post) == LITRYN_OK);
    const neutral_deletion_facts neutral =
        observe_neutral(f.syntax, transition.changes[0].old_start);
    bool changed;
    CHECK(litryn_authored_text_edit_plan_apply(edit, f.source, &changed) == LITRYN_OK && changed);
    CHECK(litryn_source_revision(f.source) == revision + 1 &&
          litryn_source_length(f.source) == strlen(after));
    unsigned char *actual = malloc(strlen(after) + 1);
    CHECK(actual != NULL);
    CHECK(litryn_source_copy(f.source, revision + 1, 0, strlen(after), actual) == LITRYN_OK);
    CHECK(memcmp(actual, after, strlen(after)) == 0);
    free(actual);
    if (!backward)
    {
        /* Compact after application but before proof consumption. The owned
         * payload and source association must not depend on physical spans. */
        CHECK(litryn_source_compact(f.source, revision + 1) == LITRYN_OK);
    }
    CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
    litryn_syntax_evidence *evidence = NULL;
    CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                              &evidence) == LITRYN_OK);
    litryn_authored_result *next = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    litryn_authored_update_measurement update;
    litryn_authored_presentation_measurement certification;
    litryn_authored_presentation_certificate *certificate = NULL;
    if (expect_local)
    {
        bool marked = false;
        size_t bytes = 0;
        size_t spans = 0;
        litryn_authored_handle owner;
        CHECK(litryn_authored_text_edit_plan_deletion_proof(edit, f.authored, f.source, &transition,
                                                            &marked, &owner, &bytes,
                                                            &spans) == LITRYN_OK &&
              marked);
        litryn_source_edit patch;
        CHECK(litryn_authored_text_edit_plan_edit(edit, 0, &patch) == LITRYN_OK);
        CHECK(bytes == patch.insert_length && (spans != 0) == (bytes != 0));
        litryn_source *unrelated = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), after, strlen(after), &unrelated) ==
              LITRYN_OK);
        unrelated->revision = revision + 1;
        CHECK(litryn_authored_text_edit_plan_deletion_proof(
                  edit, f.authored, unrelated, &transition, &marked, &owner, &bytes, &spans) ==
              LITRYN_ERROR_INVALID_ARGUMENT);
        litryn_source_destroy(unrelated);
        for (size_t fault = 0; fault < (patch.insert_length != 0 ? 2u : 1u); ++fault)
        {
            /* Owned nonconst plan bytes, exposed read-only by its query. This
             * deliberate corruption is restored before normal use. */
            unsigned char *payload = (unsigned char *)patch.insert;
            if (fault == 0)
                CHECK(litryn_authored_text_edit_plan_test_deletion_finalization(edit, true) ==
                      LITRYN_OK);
            else
                payload[0] ^= 1;
            litryn_authored_result *sentinel_result = (litryn_authored_result *)(uintptr_t)1;
            litryn_authored_sidecar *sentinel_sidecar = (litryn_authored_sidecar *)(uintptr_t)2;
            litryn_authored_presentation_certificate *sentinel_certificate =
                (litryn_authored_presentation_certificate *)(uintptr_t)3;
            litryn_authored_update_measurement sentinel_update = {.old_children = 123};
            litryn_authored_presentation_measurement sentinel_work = {.owner_queries = 456};
            CHECK(litryn_authored_update_with_presentation(
                      f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID},
                      &transition, evidence, edit, &sentinel_result, &sentinel_sidecar,
                      &sentinel_certificate, &sentinel_update,
                      &sentinel_work) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(sentinel_result == (litryn_authored_result *)(uintptr_t)1 &&
                  sentinel_sidecar == (litryn_authored_sidecar *)(uintptr_t)2 &&
                  sentinel_certificate ==
                      (litryn_authored_presentation_certificate *)(uintptr_t)3 &&
                  sentinel_update.old_children == 123 && sentinel_work.owner_queries == 456);
            if (fault == 0)
                CHECK(litryn_authored_text_edit_plan_test_deletion_finalization(edit, false) ==
                      LITRYN_OK);
            else
                payload[0] ^= 1;
        }
    }
    CHECK(litryn_authored_update_with_presentation(
              f.authored, f.sidecar, f.source, f.syntax, (litryn_source_id){SOURCE_ID}, &transition,
              evidence, edit, &next, &sidecar, &certificate, &update, &certification) == LITRYN_OK);
    const bool wider = (deletion_conservative_parser && strcmp(name, "zero_neighbors") == 0) ||
                       strcmp(name, "equal_suffix") == 0;
    const bool eligible = expect_local && !wider;
    if ((certificate != NULL) != eligible)
    {
        fprintf(stderr,
                "publication %s: certificate=%d authored=%d normalized=%zu old/new=%zu/%zu\n", name,
                (int)certification.reason, (int)update.reason, update.normalized_regions,
                update.old_children, update.new_children);
    }
    CHECK((certificate != NULL) == eligible);
    CHECK(certification.reason == (eligible
                                       ? LITRYN_AUTHORED_PRESENTATION_NONE
                                       : (expect_local ? LITRYN_AUTHORED_PRESENTATION_REGION
                                                       : LITRYN_AUTHORED_PRESENTATION_COMMAND)));
    if ((update.reason == LITRYN_AUTHORED_UPDATE_LOCAL) != expect_local)
    {
        fprintf(stderr, "witness %s authored reason %d region %zu old/new %zu/%zu\n", name,
                (int)update.reason, update.normalized_regions, update.old_children,
                update.new_children);
    }
    CHECK((update.reason == LITRYN_AUTHORED_UPDATE_LOCAL) == expect_local);
    litryn_editor_view_request current = request(&f);
    current.result = next;
    litryn_editor_view *view = NULL;
    litryn_editor_view_update_measurement view_update;
    CHECK(litryn_editor_view_update_persistent(litryn_allocator_system(), prepared, &current,
                                               certificate, &view, &view_update) == LITRYN_OK);
    if (eligible)
    {
        CHECK(view != NULL && view_update.mode == LITRYN_EDITOR_VIEW_LOCAL_REUSE &&
              view_update.owners_rebuilt == 1 && view_update.profile_projections_attempted == 1 &&
              view_update.payload_pages_allocated == 1 && certification.owner_queries <= 23 &&
              certification.locator_queries <= 9);
        litryn_editor_view_sharing_audit audit;
        CHECK(litryn_editor_view_test_sharing(prepared, view, &audit) == LITRYN_OK &&
              audit.shared_owners == preparation.owners_enumerated - 1 &&
              audit.shared_page_descriptors == view_update.shared_page_descriptors);
        CHECK(litryn_editor_view_persistent_check(view) == LITRYN_OK);
    }
    else
    {
        CHECK(view == NULL && view_update.reason == LITRYN_EDITOR_VIEW_UPDATE_NO_CERTIFICATE);
        CHECK(litryn_editor_view_create(litryn_allocator_system(), &current, &view) == LITRYN_OK);
    }
    fixture oracle;
    CHECK(build(&oracle, after, strlen(after), false, false));
    /* Independent source/frontend, with current revision metadata so the common
     * observable-view comparator can use the current authoritative bytes. */
    litryn_editor_view_destroy(oracle.full);
    litryn_authored_result_destroy(oracle.authored);
    oracle.full = NULL;
    oracle.authored = NULL;
    oracle.source->revision = revision + 1;
    CHECK(litryn_token_stream_lex(oracle.tokens, oracle.source, revision + 1) == LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(oracle.syntax, oracle.source, oracle.tokens, revision + 1) ==
          LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), oracle.source, oracle.syntax,
                                     (litryn_source_id){SOURCE_ID}, &oracle.authored) == LITRYN_OK);
    bool authored_equal = false;
    CHECK(litryn_authored_result_equal(next, oracle.authored, &authored_equal) == LITRYN_OK &&
          authored_equal);
    const litryn_editor_view_request oracle_request = request(&oracle);
    CHECK(litryn_editor_view_create(litryn_allocator_system(), &oracle_request, &oracle.full) ==
          LITRYN_OK);
    CHECK(editor_views_equal(view, oracle.full, next, oracle.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    litryn_editor_visual_target post_target;
    CHECK(litryn_editor_caret_locate_source(litryn_allocator_system(), view, f.source,
                                            (litryn_source_id){SOURCE_ID}, revision + 1,
                                            strlen(after), post, &located, &reason, &post_target,
                                            NULL) == LITRYN_OK);
    CHECK(located == LITRYN_EDITOR_CARET_LOCATION_FOUND);
    /* Hand-specified source outcomes, independent of the updated view. */
    const size_t expected_position = start;
    litryn_authored_edit_affinity expected_affinity =
        start == 0 || strcmp(name, "equal_suffix") == 0 ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                                        : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
    if (deletion_wrong_affinity_control)
        expected_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
    size_t expected_run = 0;
    size_t expected_display = 1;
    if (strcmp(name, "middle_owner") == 0)
        expected_run = 2;
    if (strcmp(name, "final_cr") == 0 || strcmp(name, "final_lf") == 0 ||
        strcmp(name, "invalid_neighbor") == 0)
        expected_run = 1;
    if (strcmp(name, "page63") == 0)
        expected_run = 63;
    if (strcmp(name, "page64") == 0)
        expected_run = 64;
    if (start == 0)
        expected_display = 0;
    if (strcmp(name, "last") == 0)
        expected_display = 3;
    if (strcmp(name, "literal_star_suffix") == 0)
    {
        expected_run = 1;
        expected_display = 2;
    }
    if (strcmp(name, "literal_star_seam") == 0)
        expected_display = 2;
    if (strcmp(name, "equal_suffix") == 0)
    {
        expected_run = 1;
        expected_display = 0;
    }
    const bool post_matches =
        post.position == expected_position && post.affinity == expected_affinity &&
        post.revision == revision + 1 && post.source_id.value == SOURCE_ID &&
        post_target.kind == LITRYN_EDITOR_VISUAL_RUN && post_target.index == expected_run &&
        post_target.display_byte_offset == expected_display;
    CHECK(check_relocation(
        &(fixture){.source = f.source, .syntax = f.syntax, .authored = next, .full = oracle.full},
        view, post, preparation.directory_height + 2));
    CHECK(litryn_source_compact(f.source, revision + 1) == LITRYN_OK);
    CHECK(editor_views_equal(view, oracle.full, next, oracle.authored, f.source,
                             (litryn_source_id){SOURCE_ID}));
    size_t retired = 0;
    size_t first = 0;
    size_t shared = 0;
    litryn_authored_origin old_envelope = {0};
    litryn_authored_origin new_envelope = {0};
    litryn_authored_kind old_kind = LITRYN_AUTHORED_PARAGRAPH;
    litryn_authored_kind new_kind = LITRYN_AUTHORED_PARAGRAPH;
    if (expect_local)
    {
        litryn_authored_handle body;
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_child(f.authored, litryn_authored_result_root(f.authored), 0,
                                           &body) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f.authored, body, &info) == LITRYN_OK);
        for (size_t i = 0; i < info.child_count; ++i)
        {
            litryn_authored_handle old_owner;
            litryn_authored_handle new_owner;
            litryn_authored_handle rebound;
            litryn_authored_origin old_origin;
            litryn_authored_origin new_origin;
            litryn_authored_kind a;
            litryn_authored_kind b;
            litryn_authored_locator locator;
            CHECK(witness_owner(f.authored, i, &old_owner, &old_origin, &a));
            CHECK(witness_owner(next, i, &new_owner, &new_origin, &b));
            CHECK(litryn_authored_locator_from_handle(f.authored, old_owner, &locator) ==
                  LITRYN_OK);
            if (litryn_authored_locator_to_handle(next, locator, &rebound) == LITRYN_OK)
            {
                CHECK(litryn_authored_handle_equal(new_owner, rebound));
                size_t mapped;
                CHECK(litryn_text_transition_map_old(&transition, old_origin.start,
                                                     old_origin.length, &mapped) == LITRYN_OK &&
                      mapped == new_origin.start && old_origin.length == new_origin.length);
                ++shared;
            }
            else
            {
                if (retired == 0)
                {
                    first = i;
                    old_envelope = old_origin;
                    new_envelope = new_origin;
                    old_kind = a;
                    new_kind = b;
                }
                else
                {
                    CHECK(i == first + retired);
                    old_envelope.length = old_origin.start + old_origin.length - old_envelope.start;
                    new_envelope.length = new_origin.start + new_origin.length - new_envelope.start;
                }
                ++retired;
            }
        }
        const size_t expected_count = wider ? 2u : 1u;
        CHECK(update.normalized_regions == 1 && update.old_children == expected_count &&
              update.new_children == expected_count && retired == expected_count);
        CHECK(evidence->region_count == 1);
        const litryn_syntax_evidence_region region =
            litryn_syntax_evidence_regions_const(evidence)[0];
        size_t normalized_first;
        size_t normalized_count;
        size_t visits = 0;
        bool safe;
        CHECK(litryn_authored_reuse_select(f.authored, region.old_start, region.old_length,
                                           &normalized_first, &normalized_count, &safe,
                                           &visits) == LITRYN_OK &&
              safe && normalized_first == first && normalized_count == retired);
    }
    printf("{\"case\":\"%s\",\"direction\":\"%s\",\"target_run\":%zu,\"target_display\":%zu,"
           "\"selected\":[%zu,%zu],\"edits\":[",
           name, backward ? "backward" : "forward", target.index, target.display_byte_offset, start,
           end);
    for (size_t i = 0; i < transition.count; ++i)
    {
        litryn_source_edit patch;
        CHECK(litryn_authored_text_edit_plan_edit(edit, i, &patch) == LITRYN_OK);
        printf("%s{\"start\":%zu,\"delete\":%zu,\"insert_hex\":", i ? "," : "", patch.start,
               patch.delete_length);
        witness_hex(patch.insert, patch.insert_length);
        printf("}");
    }
    /* Independent named publication-corpus expectations, not the admission predicate. */
    static const char *const parser_local_cases[] = {"explicit_space_neighbor",
                                                     "ascii",
                                                     "combining",
                                                     "emoji",
                                                     "first_owner",
                                                     "middle_owner",
                                                     "final_cr",
                                                     "final_lf",
                                                     "bom_crlf",
                                                     "zero_neighbors",
                                                     "comment_neighbor",
                                                     "declaration_neighbor",
                                                     "invalid_neighbor"};
    bool parser_local = false;
    for (size_t i = 0; i < sizeof(parser_local_cases) / sizeof(parser_local_cases[0]); ++i)
    {
        parser_local = parser_local || strcmp(name, parser_local_cases[i]) == 0;
    }
    CHECK(f.syntax->neutral_work.local == (parser_local && !deletion_conservative_parser));
    printf("],\"old_neutral_proof\":%s,\"neutral_ending\":%u,\"neutral_local\":%s,"
           "\"neutral_refusal\":%d",
           neutral.proof ? "true" : "false", neutral.ending,
           f.syntax->neutral_work.local ? "true" : "false", (int)f.syntax->neutral_work.reason);
    printf(",\"parser_region_bytes\":%zu,\"parser_records\":%zu", f.syntax->stats.bytes,
           f.syntax->stats.records);
    printf(",\"old_bytes\":%zu,\"new_bytes\":%zu,\"parser_full\":%s,\"evidence_regions\":%zu,"
           "\"authored_reason\":%d,\"normalized_regions\":%zu,\"old_count\":%zu,\"new_count\":%zu,"
           "\"retired\":%zu,\"changed_index\":%zu,\"shared\":%zu,\"old_kind\":%d,\"new_kind\":%d,"
           "\"old_envelope\":[%zu,%zu],\"new_envelope\":[%zu,%zu],\"certificate_reason\":%d,\"old_"
           "runs\":%zu,\"new_runs\":%zu,\"blocks\":%zu,\"post\":[%zu,%d],\"post_target\":[%zu,%zu],"
           "\"prepared_pages\":%zu}\n",
           transition.old_length, transition.new_length, evidence->full_fallback ? "true" : "false",
           evidence->region_count, (int)update.reason, update.normalized_regions,
           update.old_children, update.new_children, retired, first, shared,
           expect_local ? (int)old_kind : -1, expect_local ? (int)new_kind : -1, old_envelope.start,
           old_envelope.length, new_envelope.start, new_envelope.length, (int)certification.reason,
           litryn_editor_view_run_count(prepared), litryn_editor_view_run_count(view),
           litryn_editor_view_block_count(view), post.position, (int)post.affinity,
           post_target.index, post_target.display_byte_offset, preparation.payload_pages);
    destroy(&oracle);
    litryn_authored_presentation_certificate_destroy(certificate);
    if (backward)
    {
        litryn_editor_view_destroy(prepared);
        prepared = NULL;
        CHECK(litryn_editor_view_block_count(view) != 0);
    }
    litryn_editor_view_destroy(view);
    litryn_authored_sidecar_destroy(sidecar);
    litryn_authored_result_destroy(next);
    litryn_syntax_evidence_destroy(evidence);
    litryn_authored_text_edit_plan_destroy(edit);
    litryn_editor_view_destroy(prepared);
    destroy(&f);
    CHECK(post_matches); /* Named wrong-affinity control, after balanced cleanup. */
    return true;
}

static bool deletion_placement_neighbors(void)
{
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(deletion_publication_row("literal_star_suffix", "before\n\na*x*b\n\nafter",
                                       "before\n\na**b\n\nafter", 10, 11, i == 0, true));
        CHECK(deletion_publication_row("equal_first", "x= title\n\nafter", "= title\n\nafter", 0, 1,
                                       i == 0, true));
        CHECK(deletion_publication_row("equal_suffix", "before\n\nx= title\n\nafter",
                                       "before\n\n= title\n\nafter", 8, 9, i == 0, true));
    }
    return true;
}

static bool deletion_publication_witness(void)
{
    static const struct
    {
        const char *name, *before, *after;
        size_t start, end;
        bool local;
    } rows[] = {
        {"explicit_space", "a\\space{}b", "ab", 1, 9, true},
        {"adjacent_explicit_space", "a\\space{}\\space{}b", "a\\space{}b", 1, 9, true},
        {"explicit_space_neighbor", "abc\n\na\\space{}b", "ac\n\na\\space{}b", 1, 2, true},
        {"ascii", "abc", "ac", 1, 2, true},
        {"first", "é中z", "中z", 0, 2, true},
        {"last", "aé中", "aé", 3, 6, true},
        {"combining", "La\xcc\x8aR", "LR", 1, 4, true},
        {"emoji", "L👩‍🚀R", "LR", 1, 12, true},
        {"escape_mark", "L\\!\xcc\x81R", "LR", 1, 5, true},
        {"soft_mark", "L\r\n\xcc\x81R", "LR", 1, 5, true},
        {"surviving_soft", "ab\r\ncd", "a\r\ncd", 1, 2, true},
        {"literal_equal", "x= title", "= title", 0, 1, true},
        {"literal_star_seam", "a*x*b", "a**b", 2, 3, true},
        {"first_owner", "abc\n\n\\strong{rich} z", "ac\n\n\\strong{rich} z", 1, 2, true},
        {"middle_owner", "\\strong{rich} z\n\nabc\n\nλz", "\\strong{rich} z\n\nac\n\nλz", 18, 19,
         true},
        {"final_cr", "rich\r\rabc\r", "rich\r\rac\r", 7, 8, true},
        {"final_lf", "rich\n\nabc\n", "rich\n\nac\n", 7, 8, true},
        {"bom_crlf",
         "\xef\xbb\xbf"
         "abc\r\n",
         "\xef\xbb\xbf"
         "ac\r\n",
         4, 5, true},

        {"comment_neighbor", "-- note\n\nabc", "-- note\n\nac", 10, 11, true},
        {"declaration_neighbor", "\\ext(base)\n\nabc", "\\ext(base)\n\nac", 13, 14, true},
        {"invalid_neighbor", "bad\xff\n\nabc", "bad\xff\n\nac", 7, 8, true},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        for (size_t direction = 0; direction < 2; ++direction)
        {
            CHECK(deletion_publication_row(rows[i].name, rows[i].before, rows[i].after,
                                           rows[i].start, rows[i].end, direction == 0,
                                           rows[i].local));
        }
    }
    char before[600];
    char after[600];
    for (size_t i = 0; i < 130; ++i)
    {
        memcpy(before + i * 4, "ab\n\n", 4);
    }
    before[520] = 0;
    for (size_t owner = 63; owner <= 64; ++owner)
    {
        const size_t at = owner * 4 + 1;
        memcpy(after, before, at);
        memcpy(after + at, before + at + 1, 520 - at);
        CHECK(deletion_publication_row(owner == 63 ? "page63" : "page64", before, after, at, at + 1,
                                       true, true));
    }
    return true;
}
#endif
