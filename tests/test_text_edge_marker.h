/* Source transactions and retained Text coordinates are independent witnesses. */
static bool text_edge_marker_cases(void)
{
    const struct
    {
        const char *before, *after, *insert;
        bool backward;
        size_t run, offset, start, removed, post, post_run, post_offset;
    } cases[] = {
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", "\n\n", false, 0, 1, 1, 16, 1, 0, 1},
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", "\n\n", true, 1, 0, 1, 16, 3, 1, 0},
        {"A\\blankline{}B", "A\n\nB", "\n\n", false, 0, 1, 1, 12, 1, 0, 1},
        {"A\\blankline{}B", "A\n\nB", "\n\n", true, 1, 0, 1, 12, 3, 1, 0},
        {"\\blankline{}\n\nB", "B", "", true, 0, 0, 0, 14, 0, 0, 0},
        {"A\n\n\\blankline{}", "A", "", false, 0, 1, 1, 14, 1, 0, 1},
        {"A   \\blankline{}   B", "A   \n\nB", "\n\n", false, 0, 1, 4, 15, 1, 0, 1},
        {"A   \\blankline{}   B", "A   \n\nB", "\n\n", true, 1, 0, 4, 15, 6, 1, 0},
        {"e\xcc\x81\\blankline{}👩‍💻", "e\xcc\x81\n\n👩‍💻", "\n\n", false, 0, 3, 3,
         12, 3, 0, 3},
        {"e\xcc\x81\\blankline{}👩‍💻", "e\xcc\x81\n\n👩‍💻", "\n\n", true, 1, 0, 3, 12,
         5, 1, 0},
        {"A\\space{}\\blankline{}\\space{}B", "A\\space{}\n\n\\space{}B", "\n\n", false, 1, 1, 9,
         12, 9, 1, 1},
        {"A\\space{}\\blankline{}\\space{}B", "A\\space{}\n\n\\space{}B", "\n\n", true, 2, 0, 9, 12,
         11, 2, 0},
        {"A   \n  B\\blankline{}C", "A   \n  B\n\nC", "\n\n", false, 2, 1, 8, 12, 8, 2, 1},
        {"A\\blankline{}B   \n  C", "A\n\nB   \n  C", "\n\n", true, 1, 0, 1, 12, 3, 1, 0},
        {"A\\blankline{}\\blankline{}B", "A\\blankline{}B", "", false, 0, 1, 1, 12, 1, 0, 1},
        {"A\\blankline{}\\blankline{}B", "A\\blankline{}B", "", true, 1, 0, 13, 12, 13, 1, 0},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        for (size_t body = 0; body < 2; ++body)
        {
            char before[256];
            char after[256];
            snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", cases[i].before,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[i].after,
                     body ? "" : "");
            const size_t base = body ? 10u : 0u;
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request =
                insert_request(&f,
                               (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[i].run,
                                                             cases[i].offset},
                               NULL, 0);
            request.kind = cases[i].backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                             : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            const expected_edit edit = {base + cases[i].start, cases[i].removed, cases[i].insert,
                                        strlen(cases[i].insert)};
            CHECK(expect_edits(plan, &edit, 1));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                  post.kind == LITRYN_AUTHORED_EDIT_POST_TEXT && post.length == 0 &&
                  post.start == base + cases[i].post &&
                  post.start_affinity == (cases[i].backward
                                              ? LITRYN_AUTHORED_EDIT_BEFORE_NEXT
                                              : LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS) &&
                  post.end_affinity == post.start_affinity);
            CHECK(work.deletion.original.scalars_emitted != 0 &&
                  work.deletion.surviving.bytes_decoded == 0 && work.caret_maps_built == 0);
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                                cases[i].post_run,
                                                                cases[i].post_offset},
                                  NULL, NULL, NULL));
            CHECK(litryn_source_revision(f.source) == 2);
            const bool marker_kept = strstr(cases[i].after, "\\blankline") != NULL;
            const size_t blocks = marker_kept                              ? 3u
                                  : strstr(cases[i].after, "\n\n") != NULL ? 2u
                                                                           : 1u;
            CHECK(litryn_editor_view_block_count(f.view) == blocks);
            size_t markers = 0;
            for (size_t b = 0; b < blocks; ++b)
            {
                litryn_editor_view_block current;
                CHECK(litryn_editor_view_block_at(f.view, b, &current) == LITRYN_OK);
                if (current.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE)
                {
                    ++markers;
                    CHECK(current.run_count == 0 && current.has_empty_insertion);
                }
                else
                    CHECK(current.run_count != 0);
            }
            CHECK(markers == (marker_kept ? 1u : 0u));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    return true;
}

static bool text_edge_marker_refusals(void)
{
    const struct
    {
        const char *source;
        size_t run, offset;
        bool backward;
    } cases[] = {
        {"A\\blankline(\n-- [kee]\n)B", 0, 1, false},
        {"A\\blankline(\n-- [kee]\n)B", 1, 0, true},
        {"A\n--keep\n\\blankline{}B", 0, 1, false},
        {"A\\blankline{}\n--keep\nB", 1, 0, true},
        {"A\\blankline{}\\paragraph{B}", 0, 1, false},
        {"A\\blankline{}\n\n\\call{xx}", 0, 1, false},
        {"A\n\\tokens(key: hidden)\n\\blankline{}B", 0, 1, false},
        {"A\\blankline{}\n\\tokens(key: hidden)\nB", 1, 0, true},
        {"A\\blankline{body}B", 0, 1, false},
        {"A\\blankline(3)B", 0, 1, false},
        {"A\\namespace.blankline{}B", 0, 1, false},
        {"A\\blankline{}a\xffz", 0, 1, false},
        {"a\xffz\\blankline{}B", 1, 0, true},
        {"a\xffz\\blankline{}B", 0, 3, false},
        {"A\\blankline{}a\xffz", 1, 0, true},
        {"e\xcc\x81\\blankline{}B", 0, 1, false},
        {"A\\blankline{}e\xcc\x81", 1, 1, true},
        {"A\\space{}\\blankline{}B", 1, 2, false},
        {"é\\blankline{}B", 0, 1, false},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[i].run, cases[i].offset},
            NULL, 0);
        request.kind = cases[i].backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                         : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability edit_capability;
        litryn_editor_action_resolution resolution;
        litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &edit_capability,
            &resolution, NULL);
        if (status == LITRYN_OK && disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            fprintf(stderr, "text edge refusal %zu accepted\n", i);
        CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT ||
              (status == LITRYN_OK && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED));
        CHECK(plan == NULL && litryn_source_revision(f.source) == 1 &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    /* A real selected cluster remains Text deletion, even beside a marker. */
    for (size_t backward = 0; backward < 2; ++backward)
    {
        action_fixture f;
        CHECK(fixture_build(&f, "AB\\blankline{}CD", 16));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, backward ? 1u : 0u, 1},
            NULL, 0);
        request.kind =
            backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, NULL));
        CHECK(apply_roundtrip(&f, plan, backward ? "AB\\blankline{}D" : "A\\blankline{}CD", 15,
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                            backward ? 1u : 0u, backward ? 0u : 1u},
                              NULL, NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool text_edge_marker_validation(void)
{
    action_fixture f;
    action_fixture other;
    CHECK(fixture_build(&f, "A\\blankline{}B", 14) && fixture_build(&other, "A\\blankline{}B", 14));
    litryn_editor_view_block block;
    litryn_editor_view_block marker;
    litryn_editor_view_run run;
    CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
          litryn_editor_view_block_at(f.view, 1, &marker) == LITRYN_OK &&
          litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK);
    litryn_authored_text_edit_request request = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 14,
        .target_kind = LITRYN_AUTHORED_EDIT_BLANKLINE,
        .target = marker.owner,
        .selection = {1, 0, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_BEFORE_NEXT}};
    for (size_t variant = 0; variant < 4; ++variant)
    {
        litryn_authored_correction_text retained = {block.owner, run.text, 1};
        if (variant == 0)
            retained.text = litryn_authored_handle_null();
        if (variant == 1)
            retained.paragraph = litryn_authored_handle_null();
        if (variant == 2)
            retained.position = 0;
        if (variant == 3)
            retained.paragraph = marker.owner;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_action_measurement work;
        litryn_editor_action_measurement saved;
        memset(&work, 0x53, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        litryn_result status = litryn_editor_paragraph_correction_plan_create(
            litryn_allocator_system(), &request, LITRYN_AUTHORED_CORRECTION_FORWARD, &retained,
            &plan, &disposition, &capability, &work);
        if (variant < 2)
        {
            CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT &&
                  plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
                  memcmp(&work, &saved, sizeof(work)) == 0);
            litryn_authored_correction_side sides[2];
            litryn_authored_correction_side saved_sides[2];
            litryn_authored_edit_measurement stage_work;
            litryn_authored_edit_measurement saved_stage;
            memset(sides, 0x21, sizeof(sides));
            memcpy(saved_sides, sides, sizeof(sides));
            memset(&stage_work, 0x65, sizeof(stage_work));
            memcpy(&saved_stage, &stage_work, sizeof(stage_work));
            CHECK(litryn_authored_paragraph_correction_stage(
                      litryn_allocator_system(), &request, LITRYN_AUTHORED_CORRECTION_FORWARD,
                      &retained, sides, &plan, &disposition, &capability,
                      &stage_work) == LITRYN_ERROR_INVALID_ARGUMENT);
            CHECK(memcmp(sides, saved_sides, sizeof(sides)) == 0 &&
                  memcmp(&stage_work, &saved_stage, sizeof(stage_work)) == 0 &&
                  plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY);
        }
        else
            CHECK(status == LITRYN_OK && plan == NULL &&
                  disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
    }
    for (size_t variant = 0; variant < 7; ++variant)
    {
        litryn_editor_action_request action = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
        action.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        if (variant == 0)
            action.source = other.source;
        if (variant == 1)
            action.result = other.authored;
        if (variant == 2)
            action.view = other.view;
        if (variant == 3)
            action.source_id.value++;
        if (variant == 4)
            action.expected_revision = 0;
        if (variant == 5)
            action.kind = (litryn_editor_action_kind)99;
        if (variant == 6)
            action.line_ending = (litryn_authored_edit_line_ending)99;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_resolution saved_resolution;
        litryn_editor_action_measurement work;
        litryn_editor_action_measurement saved;
        memset(&resolution, 0x29, sizeof(resolution));
        memcpy(&saved_resolution, &resolution, sizeof(resolution));
        memset(&work, 0x37, sizeof(work));
        memcpy(&saved, &work, sizeof(work));
        litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &action, &plan, &disposition, &capability, &edit_capability,
            &resolution, &work);
        CHECK(status ==
              (variant == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
              edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&resolution, &saved_resolution, sizeof(resolution)) == 0 &&
              memcmp(&work, &saved, sizeof(work)) == 0);
    }
    CHECK(litryn_source_revision(f.source) == 1 && source_equals(&f, "A\\blankline{}B", 14));
    fixture_destroy(&other);
    fixture_destroy(&f);
    return true;
}

static bool text_edge_marker_work(bool full)
{
    const struct
    {
        size_t owners, width, gap;
    } cases[] = {{0, 5, 0},     {10, 5, 0},  {1000, 5, 0}, {0, 100, 0},
                 {0, 10000, 0}, {0, 5, 100}, {0, 5, 10000}};

    for (size_t n = 0; n < COUNT(cases); ++n)
    {
        const size_t owners = cases[n].owners;
        const size_t width = cases[n].width;
        const size_t gap = cases[n].gap;
        if (!full && (width > 100 || gap > 100))
            continue;
        size_t length = owners * 7 + 2 * width + 12 + gap;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        for (size_t i = 0; i < owners; ++i)
            memcpy(bytes + i * 7, "Other\n\n", 7);
        memset(bytes + owners * 7, 'a', width);
        memcpy(bytes + owners * 7 + width, "\\blankline{}", 12);
        memset(bytes + owners * 7 + width + 12, '\n', gap);
        memset(bytes + owners * 7 + width + 12 + gap, 'b', width);
        for (size_t persistent = 0; persistent < 2; ++persistent)
        {
            action_fixture f;
            CHECK(fixture_build(&f, bytes, length));
            if (persistent)
            {
                const litryn_editor_view_request current = {f.source,    f.syntax, f.authored,
                                                            {SOURCE_ID}, 1,        length};
                litryn_editor_view *prepared = NULL;
                litryn_editor_view_preparation_measurement preparation;
                CHECK(litryn_editor_view_prepare_persistent(litryn_allocator_system(), f.view,
                                                            &current, &prepared,
                                                            &preparation) == LITRYN_OK);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            for (size_t backward = 0; backward < 2; ++backward)
            {
                litryn_editor_action_request request = insert_request(
                    &f,
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, owners + backward,
                                                  backward ? 0u : width},
                    NULL, 0);
                request.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                        : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement work;
                CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
                CHECK(work.deletion.original.bytes_decoded == width &&
                      work.correction_boundaries[0].bytes_decoded == width &&
                      work.correction_boundaries[1].bytes_decoded == width &&
                      work.caret_maps_built == 0 &&
                      work.authored_edit.authored_records_inspected < 100 &&
                      work.authored_edit.context_bytes_inspected < 128 + width + 4 * gap);
                printf(
                    "text edge correction backward=%zu persistent=%zu unrelated=%zu width=%zu "
                    "gap=%zu "
                    "original=%zu sides=%zu/%zu records=%zu source=%zu allocations=%zu "
                    "directories=%zu pages=%zu ownership_records=%zu ownership_source=%zu "
                    "blocks=%zu runs=%zu\n",
                    backward, persistent, owners, width, gap, work.deletion.original.bytes_decoded,
                    work.correction_boundaries[0].bytes_decoded,
                    work.correction_boundaries[1].bytes_decoded,
                    work.authored_edit.authored_records_inspected,
                    work.authored_edit.context_bytes_inspected, work.authored_edit.allocation_calls,
                    work.caret_query.record_directory_nodes, work.caret_query.record_page_owners,
                    work.deletion_ownership.authored_records_inspected,
                    work.deletion_ownership.context_bytes_inspected, work.block_records_queried,
                    work.run_records_queried);
                litryn_authored_text_edit_plan_destroy(plan);
            }
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}
