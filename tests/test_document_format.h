#ifndef LITRYN_TEST_DOCUMENT_FORMAT_H
#define LITRYN_TEST_DOCUMENT_FORMAT_H

static litryn_editor_range_action_request document_request(action_fixture *f, size_t first,
                                                           size_t start, size_t last, size_t end)
{
    litryn_editor_range_action_request request = deletion_range_request(f, first, start, last, end);
    request.operation = LITRYN_EDITOR_RANGE_ACTION_SET_WRAPPER;
    request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_EMPHASIS;
    request.as.wrapper.state = LITRYN_AUTHORED_EDIT_WRAPPER_ON;
    return request;
}

/* No-op plans retain structure independently of the number of enclosed bytes. */
static bool document_boundary_plans(void)
{
    const char *sources[] = {"\\blankline{}\\blankline{}", "A\\blankline{}"};
    for (size_t row = 0; row < COUNT(sources); ++row)
        for (size_t body = 0; body < 2; ++body)
            for (size_t storage = 0; storage < 3; ++storage)
            {
                action_fixture f;
                char before[128];
                snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", sources[row],
                         body ? "" : "");
                CHECK(fixture_build(&f, before, strlen(before)));
                if (storage != 0)
                {
                    const litryn_source_edit add = {1, 0, "!", 1};
                    const litryn_source_edit remove = {1, 1, NULL, 0};
                    CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
                          litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK &&
                          replacement_rebuild(&f));
                }
                const litryn_u64 revision = litryn_source_revision(f.source);
                if (storage == 2)
                    CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK);
                litryn_editor_range_action_request request = document_request(&f, 0, 1, 1, 0);
                request.visual.start.kind = request.visual.end.kind =
                    LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY;
                test_allocator_state allocator = {0};
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_authored_edit_disposition disposition;
                litryn_authored_edit_capability capability;
                litryn_editor_selection_range range;
                litryn_editor_range_action_measurement work;
                CHECK(litryn_editor_range_action_plan_create(
                          test_allocator_make(&allocator), &request, &plan, &disposition,
                          &capability, &range, &work) == LITRYN_OK &&
                      plan && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                      capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                      litryn_authored_text_edit_plan_edit_count(plan) == 0 &&
                      work.authored_edit.emitted_edit_count == 0 &&
                      work.authored_edit.emitted_insert_bytes == 0);
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.start == body * 10 + (row ? 1u : 12u) && post.length == 0 &&
                      post.revision == revision && post.source_id.value == SOURCE_ID &&
                      post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
                      post.end_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      post.roles[0] == LITRYN_AUTHORED_SELECTION_AFTER_BLOCK &&
                      post.roles[1] == LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK);
                litryn_text_transition transition = {.count = SIZE_MAX};
                CHECK(litryn_authored_text_edit_plan_transition(plan, &transition) ==
                          LITRYN_ERROR_INVALID_ARGUMENT &&
                      transition.count == SIZE_MAX);
                bool present = true;
                litryn_authored_handle proof;
                size_t payload_bytes;
                size_t payload_spans;
                CHECK(litryn_authored_text_edit_plan_deletion_proof(
                          plan, f.authored, f.source, NULL, &present, &proof, &payload_bytes,
                          &payload_spans) == LITRYN_OK &&
                      !present && payload_bytes == 0 && payload_spans == 0);
                printf("boundary plan row=%zu body=%zu storage=%zu owners=%zu projections=%zu "
                       "unicode=%zu "
                       "copied=%zu edits=%zu payload=%zu allocations=%zu\n",
                       row, body, storage, work.formatting_ownership.formatting_body_owners,
                       work.formatting_ownership.formatting_paragraphs,
                       work.formatting_boundaries.bytes_decoded,
                       work.authored_edit.source_bytes_copied,
                       work.authored_edit.emitted_edit_count,
                       work.authored_edit.emitted_insert_bytes, allocator.attempts);
                litryn_authored_text_edit_plan_destroy(plan);
                CHECK(allocator.live_count == 0 && !allocator.metadata_error);
                for (size_t fail = 1; fail <= allocator.attempts; ++fail)
                {
                    test_allocator_state failing = {.fail_on_attempt = fail};
                    plan = (void *)(uintptr_t)1;
                    disposition = LITRYN_AUTHORED_EDIT_UNSUPPORTED;
                    capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
                    litryn_editor_selection_range saved_range;
                    litryn_editor_range_action_measurement saved;
                    memset(&range, 0x36, sizeof(range));
                    memcpy(&saved_range, &range, sizeof(range));
                    memset(&work, 0x57, sizeof(work));
                    memcpy(&saved, &work, sizeof(work));
                    CHECK(litryn_editor_range_action_plan_create(
                              test_allocator_make(&failing), &request, &plan, &disposition,
                              &capability, &range, &work) == LITRYN_ERROR_OUT_OF_MEMORY &&
                          plan == (void *)(uintptr_t)1 &&
                          disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
                          capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                          memcmp(&range, &saved_range, sizeof(range)) == 0 &&
                          memcmp(&work, &saved, sizeof(work)) == 0 && failing.live_count == 0 &&
                          failing.allocations == failing.deallocations);
                }
                CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request,
                                                             &plan, &disposition, &capability,
                                                             &range, NULL) == LITRYN_OK &&
                      plan);
                litryn_editor_selection_disposition mapped;
                litryn_editor_selection_reason reason;
                CHECK(litryn_editor_selection_map_range(f.view, f.authored, f.source,
                                                        strlen(before), post, &mapped, &reason,
                                                        &range, NULL) == LITRYN_OK &&
                      mapped == LITRYN_EDITOR_SELECTION_MAPPED &&
                      range.endpoints[0].target.index == 0 && range.endpoints[1].target.index == 1);
                /* Owning mapper rejects reversed roles/order without replacing its output. */
                litryn_editor_selection_range saved_range = range;
                litryn_authored_edit_post_selection reversed = post;
                reversed.roles[0] = LITRYN_AUTHORED_SELECTION_BEFORE_BLOCK;
                reversed.roles[1] = LITRYN_AUTHORED_SELECTION_AFTER_BLOCK;
                reversed.start_affinity = LITRYN_AUTHORED_EDIT_BEFORE_NEXT;
                reversed.end_affinity = LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS;
                CHECK(litryn_editor_selection_map_range(f.view, f.authored, f.source,
                                                        strlen(before), reversed, &mapped, &reason,
                                                        &range, NULL) == LITRYN_OK &&
                      mapped == LITRYN_EDITOR_SELECTION_UNSUPPORTED &&
                      memcmp(&range, &saved_range, sizeof(range)) == 0);
                CHECK(litryn_source_compact(f.source, revision) == LITRYN_OK &&
                      oracle_equal(&f, before, strlen(before)));
                litryn_source *source = f.source;
                f.source = NULL;
                fixture_destroy(&f);
                bool changed = true;
                CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                      !changed && litryn_source_revision(source) == revision);
                litryn_authored_edit_post_selection detached;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &detached) == LITRYN_OK &&
                      detached.start == post.start && detached.length == 0 &&
                      detached.roles[0] == post.roles[0] && detached.roles[1] == post.roles[1]);
                litryn_authored_text_edit_plan_destroy(plan);
                litryn_source_destroy(source);
            }
    return true;
}

static bool document_format_plans(bool structural)
{
    const char *before = "One\n\nTwo\n\nThree";
    const char *after = "\\emph{One}\n\n\\emph{Two}\n\n\\emph{Three}";
    const expected_edit edits[] = {{0, 0, "\\emph{", 6},  {3, 0, "}", 1},
                                   {5, 0, "\\emph{", 6},  {8, 0, "}", 1},
                                   {10, 0, "\\emph{", 6}, {15, 0, "}", 1}};
    for (size_t detached = 0; detached < 2; ++detached)
    {
        action_fixture f;
        action_fixture frozen;
        CHECK(fixture_build(&f, before, strlen(before)) &&
              fixture_build(&frozen, before, strlen(before)));
        litryn_editor_range_action_request request = document_request(&f, 0, 0, 2, 5);
        if (structural)
        {
            request.visual.start.kind = LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY;
            request.visual.end.kind = LITRYN_EDITOR_VISUAL_BLOCK_BOUNDARY;
            request.visual.end.display_byte_offset = 1;
        }
        test_allocator_state allocator = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&allocator), &request,
                                                     &plan, &disposition, &capability, &range,
                                                     &work) == LITRYN_OK &&
              plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              expect_edits(plan, edits, COUNT(edits)));
        CHECK(work.formatting_ownership.formatting_paragraphs == 3 &&
              work.formatting_ownership.formatting_body_owners == 3 &&
              work.formatting_boundaries.bytes_decoded == 11 &&
              work.authored_edit.emitted_edit_count == 6);
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == (structural ? 0u : 6u) && post.length == (structural ? 36u : 29u) &&
              post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
              post.end_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocator.live_count == 0 && !allocator.metadata_error);
        for (size_t fail = 1; fail <= allocator.attempts; ++fail)
        {
            test_allocator_state failing = {.fail_on_attempt = fail};
            plan = (void *)(uintptr_t)1;
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
            capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
            litryn_editor_selection_range saved_range;
            litryn_editor_range_action_measurement saved;
            memset(&range, 0x36, sizeof(range));
            memcpy(&saved_range, &range, sizeof(range));
            memset(&work, 0x57, sizeof(work));
            memcpy(&saved, &work, sizeof(work));
            CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&failing), &request,
                                                         &plan, &disposition, &capability, &range,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  plan == (void *)(uintptr_t)1 && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  memcmp(&range, &saved_range, sizeof(range)) == 0 &&
                  memcmp(&work, &saved, sizeof(work)) == 0 && failing.live_count == 0 &&
                  failing.allocations == failing.deallocations);
        }
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     &work) == LITRYN_OK &&
              plan);
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
        if (!detached)
        {
            CHECK(immutable_transition(&f, &frozen, plan, after));
            litryn_editor_selection_reason reason;
            litryn_editor_selection_disposition mapped;
            CHECK(litryn_editor_selection_map_range(f.view, f.authored, f.source, strlen(after),
                                                    post, &mapped, &reason, &range,
                                                    NULL) == LITRYN_OK &&
                  mapped == LITRYN_EDITOR_SELECTION_MAPPED);
        }
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            unsigned char actual[64];
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed && litryn_source_copy(source, 2, 0, strlen(after), actual) == LITRYN_OK &&
                  memcmp(actual, after, strlen(after)) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
        fixture_destroy(&frozen);
    }
    return true;
}

static bool document_format_storage(void)
{
    const char *before = "a\\strong{bc}\\strong{de}f";
    const char *after = "a\\strong{b\\emph{c}}\\strong{\\emph{d}e}f";
    for (size_t split = 0; split <= strlen(before); ++split)
    {
        action_fixture f;
        CHECK(fixture_build(&f, before, strlen(before)));
        const litryn_source_edit add = {split, 0, "!", 1};
        const litryn_source_edit remove = {split, 1, NULL, 0};
        CHECK(litryn_source_apply(f.source, 1, &add, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &remove, 1) == LITRYN_OK && replacement_rebuild(&f));
        litryn_editor_range_action_request request = document_request(&f, 1, 1, 2, 1);
        request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_EMPHASIS;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_PREPARED && plan);
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == 16 && post.length == 18);
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        bool changed;
        CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK &&
              changed && source_equals(&f, after, strlen(after)) && replacement_rebuild(&f) &&
              oracle_equal(&f, after, strlen(after)));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    action_fixture f;
    CHECK(fixture_build(&f, "One\n\nAnother", 12));
    const litryn_editor_range_action_request request = document_request(&f, 0, 3, 1, 0);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 NULL) == LITRYN_OK &&
          plan && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    litryn_authored_edit_post_selection post;
    CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
          post.start == 3 && post.length == 2 &&
          post.start_affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS &&
          post.end_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && !changed &&
          litryn_source_revision(f.source) == 1 && source_equals(&f, "One\n\nAnother", 12));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&f);
    return true;
}

static bool document_format_association(void)
{
    action_fixture f;
    action_fixture other;
    CHECK(fixture_build(&f, "One\n\nTwo", 8) && fixture_build(&other, "One\n\nTwo", 8));
    litryn_editor_view_run first;
    litryn_editor_view_run last;
    litryn_editor_view_block a;
    litryn_editor_view_block b;
    CHECK(litryn_editor_view_run_at(f.view, 0, &first) == LITRYN_OK &&
          litryn_editor_view_run_at(f.view, 1, &last) == LITRYN_OK &&
          litryn_editor_view_block_at(f.view, first.block, &a) == LITRYN_OK &&
          litryn_editor_view_block_at(f.view, last.block, &b) == LITRYN_OK);
    const litryn_authored_format_range_request request = {
        .first = {.source = f.source,
                  .syntax = f.syntax,
                  .result = f.authored,
                  .source_id = {SOURCE_ID},
                  .expected_revision = 1,
                  .expected_length = 8,
                  .paragraph = a.owner,
                  .text = first.text,
                  .selection = {0, 8, LITRYN_AUTHORED_EDIT_BEFORE_NEXT,
                                LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}},
        .last_paragraph = b.owner,
        .last_text = last.text};
    for (size_t field = 0; field < 6; ++field)
    {
        litryn_authored_format_range_request bad = request;
        if (field == 0)
            bad.first.source = NULL;
        if (field == 1)
            bad.first.syntax = NULL;
        if (field == 2)
            bad.first.result = NULL;
        if (field == 3)
            ++bad.first.source_id.value;
        if (field == 4)
            ++bad.first.expected_revision;
        if (field == 5)
            ++bad.first.expected_length;
        litryn_authored_format_range *range = (void *)(uintptr_t)1;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_CAPABLE;
        litryn_authored_edit_measurement work;
        litryn_authored_edit_measurement saved;
        memset(&work, 0x72, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        CHECK(litryn_authored_format_range_create(litryn_allocator_system(), &bad, &range,
                                                  &capability, &work) != LITRYN_OK &&
              range == (void *)(uintptr_t)1 && capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
              memcmp(&work, &saved, sizeof(work)) == 0);
    }
    litryn_authored_format_range *range = NULL;
    litryn_authored_edit_capability capability;
    litryn_authored_edit_measurement work;
    CHECK(litryn_authored_format_range_create(litryn_allocator_system(), &request, &range,
                                              &capability, &work) == LITRYN_OK &&
          range && capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    CHECK(litryn_authored_format_range_plan(litryn_allocator_system(), range,
                                            LITRYN_AUTHORED_WRAPPER_EMPHASIS,
                                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, &plan, &disposition,
                                            &capability, &work) == LITRYN_OK &&
          plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
    bool changed = true;
    CHECK(litryn_authored_text_edit_plan_apply(plan, other.source, &changed) ==
              LITRYN_ERROR_INVALID_ARGUMENT &&
          changed && litryn_source_revision(other.source) == 1 &&
          source_equals(&other, "One\n\nTwo", 8));
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    litryn_authored_text_edit_plan_destroy(plan);
    plan = (void *)(uintptr_t)1;
    disposition = LITRYN_AUTHORED_EDIT_NOOP;
    capability = LITRYN_AUTHORED_EDIT_CAPABLE;
    litryn_authored_edit_measurement saved;
    memset(&work, 0x17, sizeof(work));
    memcpy(&saved, &work, sizeof(work));
    CHECK(litryn_authored_format_range_plan(litryn_allocator_system(), range,
                                            LITRYN_AUTHORED_WRAPPER_EMPHASIS,
                                            LITRYN_AUTHORED_EDIT_WRAPPER_ON, &plan, &disposition,
                                            &capability, &work) == LITRYN_ERROR_REVISION_MISMATCH &&
          plan == (void *)(uintptr_t)1 && disposition == LITRYN_AUTHORED_EDIT_NOOP &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE && memcmp(&work, &saved, sizeof(work)) == 0);
    litryn_authored_format_range_destroy(range);
    fixture_destroy(&f);
    fixture_destroy(&other);
    return true;
}

/* Root document-range oracle for the native sentence-wrapper seam. Both
 * endpoints span separate Text owners, so this exercises the document planner,
 * independently of the native host and the single-Text wrapper fast path. */
static bool document_sentence_wrapper(void)
{
    const char *input = "Hello \\strong{world}.";
    action_fixture f;
    CHECK(fixture_build(&f, input, strlen(input)));
    litryn_editor_range_action_request request = document_request(&f, 0, 0, 1, 5);
    request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG;
    request.as.wrapper.state = LITRYN_AUTHORED_EDIT_WRAPPER_OFF;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_authored_edit_disposition disposition;
    litryn_authored_edit_capability capability;
    litryn_editor_selection_range range;
    litryn_editor_range_action_measurement work;
    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                 &disposition, &capability, &range,
                                                 &work) == LITRYN_OK);
    CHECK(plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
          capability == LITRYN_AUTHORED_EDIT_CAPABLE);
    bool changed = false;
    CHECK(litryn_authored_text_edit_plan_apply(plan, f.source, &changed) == LITRYN_OK && changed);
    CHECK(source_equals(&f, "Hello world.", 12));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&f);
    return true;
}

static bool document_format_controls(void)
{
    CHECK(document_sentence_wrapper());

    static const struct
    {
        const char *source;
        size_t first, start, last, end;
        bool admitted;
    } rows[] = {
        {"a\\emph{́b}", 0, 0, 1, 0, false},
        {"a\\emph{́b}", 0, 0, 1, 2, true},
        {"👩\\emph{‍💻x}", 0, 0, 1, 3, false},
        {"👩\\emph{‍💻x}", 0, 0, 1, 7, true},
        {"🇦\\emph{🇧🇨}", 0, 0, 1, 0, false},
        {"🇦\\emph{🇧🇨}", 0, 0, 1, 4, true},
        {"a\\emph{b}\\strong{z\xff}", 0, 0, 1, 1, false},
        {"a\\newline{}\\emph{b}", 0, 0, 2, 1, false},
        {"a\\space{}\\emph{b}", 0, 0, 2, 1, true},
        {"a\\*\\emph{b}", 0, 0, 2, 1, true},
        {"a\\emph{b}\\newline{}c", 0, 0, 1, 1, true},
        {"a\n\n-- [keep] \n\nb", 0, 0, 1, 1, false},
        {"a\n\n\\blankline(-- [keep]\n)\n\nb", 0, 0, 1, 1, false},
        {"a\n\n\\unknown{opaque}\n\nb", 0, 0, 1, 1, false},
        {"a\n\n\\format{opaque}\n\nb", 0, 0, 1, 1, false},
    };

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, rows[i].source, strlen(rows[i].source)));
        litryn_editor_range_action_request request =
            document_request(&f, rows[i].first, rows[i].start, rows[i].last, rows[i].end);
        request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     &work) == LITRYN_OK);
        if ((disposition == LITRYN_AUTHORED_EDIT_PREPARED) != rows[i].admitted)
            fprintf(stderr, "document control=%zu disposition=%d capability=%d\n", i, disposition,
                    capability);
        CHECK((disposition == LITRYN_AUTHORED_EDIT_PREPARED) == rows[i].admitted &&
              source_equals(&f, rows[i].source, strlen(rows[i].source)));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool document_format_work(void)
{
    const size_t paragraphs[] = {2, 8, 32};
    const size_t widths[] = {8, 128};
    const size_t unrelated[] = {0, 100, 1000};
    for (size_t p = 0; p < COUNT(paragraphs); ++p)
        for (size_t w = 0; w < COUNT(widths); ++w)
            for (size_t depth = 0; depth <= 3; depth += 3)
            {
                litryn_editor_range_action_measurement baseline = {0};
                for (size_t n = 0; n < COUNT(unrelated); ++n)
                {
                    const size_t length =
                        paragraphs[p] * (widths[w] + depth * 7 + 2) + unrelated[n] * 6;
                    char *input = malloc(length + 1);
                    CHECK(input != NULL);
                    size_t at = 0;
                    for (size_t i = 0; i < paragraphs[p]; ++i)
                    {
                        for (size_t d = 0; d < depth; ++d)
                        {
                            memcpy(input + at, "\\emph{", 6);
                            at += 6;
                        }
                        memset(input + at, 'a', widths[w]);
                        at += widths[w];
                        for (size_t d = 0; d < depth; ++d)
                            input[at++] = '}';
                        memcpy(input + at, "\n\n", 2);
                        at += 2;
                    }
                    for (size_t i = 0; i < unrelated[n]; ++i)
                    {
                        memcpy(input + at, "Tail\n\n", 6);
                        at += 6;
                    }
                    CHECK(at == length);
                    input[at] = 0;
                    action_fixture f;
                    CHECK(fixture_build(&f, input, length));
                    const litryn_editor_range_action_request request =
                        document_request(&f, 0, 0, paragraphs[p] - 1, widths[w]);
                    litryn_editor_range_action_request strong = request;
                    strong.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG;
                    litryn_authored_text_edit_plan *plan = NULL;
                    litryn_authored_edit_disposition disposition;
                    litryn_authored_edit_capability capability;
                    litryn_editor_selection_range range;
                    litryn_editor_range_action_measurement work;
                    const clock_t started = clock();
                    CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &strong,
                                                                 &plan, &disposition, &capability,
                                                                 &range, &work) == LITRYN_OK &&
                          plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED);
                    const double micros =
                        (double)(clock() - started) * 1000000.0 / (double)CLOCKS_PER_SEC;
                    CHECK(work.formatting_ownership.formatting_body_owners == paragraphs[p] &&
                          work.formatting_ownership.formatting_paragraphs == paragraphs[p] &&
                          work.formatting_boundaries.bytes_decoded == paragraphs[p] * widths[w] &&
                          work.authored_edit.emitted_edit_count == paragraphs[p] * 2 &&
                          work.authored_edit.emitted_insert_bytes == paragraphs[p] * 9);
                    if (n == 0)
                        baseline = work;
                    else
                        CHECK(work.authored_edit.source_bytes_copied ==
                                  baseline.authored_edit.source_bytes_copied &&
                              work.authored_edit.context_bytes_inspected ==
                                  baseline.authored_edit.context_bytes_inspected &&
                              work.authored_edit.allocation_calls ==
                                  baseline.authored_edit.allocation_calls &&
                              work.formatting_ownership.profile_events_inspected ==
                                  baseline.formatting_ownership.profile_events_inspected &&
                              work.formatting_ownership.profile_allocation_calls ==
                                  baseline.formatting_ownership.profile_allocation_calls);
                    printf("document format paragraphs=%zu Texts=%zu width=%zu selected_bytes=%zu "
                           "depth=%zu unrelated=%zu endpoint_bytes=%zu body_probes=%zu "
                           "projections=%zu events=%zu unicode_bytes=%zu unicode_calls=%zu "
                           "plan_copied=%zu edits=%zu emitted=%zu allocations=%zu plan_us=%.1f\n",
                           paragraphs[p], paragraphs[p], widths[w], paragraphs[p] * widths[w],
                           depth, unrelated[n],
                           work.selection.endpoints[0].query.literal_bytes_inspected +
                               work.selection.endpoints[1].query.literal_bytes_inspected,
                           work.formatting_ownership.authored_records_inspected,
                           work.formatting_ownership.formatting_paragraphs,
                           work.formatting_ownership.profile_events_inspected,
                           work.formatting_boundaries.bytes_decoded,
                           work.formatting_boundaries.boundary_calls,
                           work.authored_edit.source_bytes_copied,
                           work.authored_edit.emitted_edit_count,
                           work.authored_edit.emitted_insert_bytes,
                           work.formatting_ownership.allocation_calls +
                               work.formatting_ownership.profile_allocation_calls +
                               work.authored_edit.allocation_calls,
                           micros);
                    litryn_authored_text_edit_plan_destroy(plan);
                    fixture_destroy(&f);
                    free(input);
                }
            }
    const size_t pairs[] = {1, 8, 64};
    for (size_t t = 0; t < COUNT(pairs); ++t)
        for (size_t n = 0; n <= 1000; n += 1000)
        {
            const size_t length = pairs[t] * 9 + n * 6;
            char *input = malloc(length + 1);
            CHECK(input != NULL);
            size_t at = 0;
            for (size_t i = 0; i < pairs[t]; ++i)
            {
                memcpy(input + at, "a\\emph{b}", 9);
                at += 9;
            }
            for (size_t i = 0; i < n; ++i)
            {
                memcpy(input + at, "\n\nTail", 6);
                at += 6;
            }
            input[at] = 0;
            action_fixture f;
            CHECK(at == length && fixture_build(&f, input, length));
            litryn_editor_range_action_request request =
                document_request(&f, 0, 0, pairs[t] * 2 - 1, 1);
            request.as.wrapper.kind = LITRYN_AUTHORED_WRAPPER_STRONG;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_authored_edit_capability capability;
            litryn_editor_selection_range range;
            litryn_editor_range_action_measurement work;
            CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                         &disposition, &capability, &range,
                                                         &work) == LITRYN_OK &&
                  plan && disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
                  work.formatting_ownership.formatting_paragraphs == 1 &&
                  work.formatting_boundaries.bytes_decoded == pairs[t] * 2 &&
                  work.authored_edit.emitted_edit_count == pairs[t] * 4);
            printf("document format paragraphs=1 Texts=%zu width=1 unrelated=%zu projections=%zu "
                   "unicode_bytes=%zu edits=%zu emitted=%zu plan_copied=%zu\n",
                   pairs[t] * 2, n, work.formatting_ownership.formatting_paragraphs,
                   work.formatting_boundaries.bytes_decoded, work.authored_edit.emitted_edit_count,
                   work.authored_edit.emitted_insert_bytes, work.authored_edit.source_bytes_copied);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
            free(input);
        }
    return true;
}

#endif
