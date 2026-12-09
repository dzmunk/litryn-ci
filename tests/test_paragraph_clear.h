/* Whole-visible-grapheme clearing uses real discovery and exact source plans. */
static bool paragraph_clear_cases(void)
{
    const struct
    {
        const char *before, *after;
        size_t start, end, first_run, last_run, last_offset, marker, blocks;
    } cases[] = {
        {"X", "\\blankline{}", 0, 1, 0, 0, 1, 0, 1},
        {"é", "\\blankline{}", 0, 2, 0, 0, 2, 0, 1},
        {"\n  X \n", "\n  \\blankline{} \n", 3, 4, 0, 0, 1, 0, 1},
        {"\r\n\tX \r\n", "\r\n\t\\blankline{} \r\n", 3, 4, 0, 0, 1, 0, 1},
        {"\r X\t\r", "\r \\blankline{}\t\r", 2, 3, 0, 0, 1, 0, 1},
        {"e\xcc\x81", "\\blankline{}", 0, 3, 0, 0, 3, 0, 1},
        {"👩‍💻", "\\blankline{}", 0, 11, 0, 0, 11, 0, 1},
        {"\\!", "\\blankline{}", 0, 2, 0, 0, 1, 0, 1},
        {"\\space{}", "\\blankline{}", 0, 8, 0, 0, 1, 0, 1},
        {"\\space{}\xcc\x81", "\\blankline{}", 0, 10, 0, 1, 2, 0, 1},
        {"\\!\xcc\x81", "\\blankline{}", 0, 4, 0, 1, 2, 0, 1},
        {"   X   ", "   \\blankline{}   ", 3, 4, 0, 0, 1, 0, 1},
        {" X ", " \\blankline{} ", 1, 2, 0, 0, 1, 0, 1},
        {"\t X \t", "\t \\blankline{} \t", 2, 3, 0, 0, 1, 0, 1},
        {"A\n\nX\n\nB", "A\n\n\\blankline{}\n\nB", 3, 4, 1, 1, 1, 1, 3},
        {"X\n\nB", "\\blankline{}\n\nB", 0, 1, 0, 0, 1, 0, 2},
        {"A\n\nX", "A\n\n\\blankline{}", 3, 4, 1, 1, 1, 1, 2},
        {"\\blankline{}X\\blankline{}", "\\blankline{}\\blankline{}\\blankline{}", 12, 13, 0, 0, 1,
         1, 3},
        {"A\r\n\r\nX\r\n\r\nB", "A\r\n\r\n\\blankline{}\r\n\r\nB", 5, 6, 1, 1, 1, 1, 3},
        {"A\r\rX\r\rB", "A\r\r\\blankline{}\r\rB", 3, 4, 1, 1, 1, 1, 3},
    };

    for (size_t c = 0; c < COUNT(cases); ++c)
    {
        for (size_t body = 0; body < 2; ++body)
        {
            for (size_t backward = 0; backward < 2; ++backward)
            {
                char before[256];
                char after[256];
                snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "",
                         cases[c].before, body ? "" : "");
                snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[c].after,
                         body ? "" : "");
                size_t base = body ? 10u : 0u;
                action_fixture f;
                CHECK(fixture_build(&f, before, strlen(before)));
                litryn_editor_action_request request = insert_request(
                    &f,
                    (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                  backward ? cases[c].last_run : cases[c].first_run,
                                                  backward ? cases[c].last_offset : 0},
                    NULL, 0);
                request.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                        : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                litryn_authored_text_edit_plan *plan = NULL;
                litryn_editor_action_resolution resolution;
                litryn_editor_action_measurement work;
                CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
                const expected_edit edit = {base + cases[c].start, cases[c].end - cases[c].start,
                                            "\\blankline{}", 12};
                CHECK(expect_edits(plan, &edit, 1));
                litryn_authored_edit_post_selection post;
                CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
                      post.kind == LITRYN_AUTHORED_EDIT_POST_BLANKLINE &&
                      post.start == base + cases[c].start && post.length == 0 &&
                      post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT &&
                      post.end_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
                CHECK(work.deletion.original.scalars_emitted != 0 &&
                      work.deletion.surviving.bytes_decoded == 0 &&
                      work.deletion.allocation_calls == 0 && work.caret_maps_built == 0);
                CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                      (litryn_editor_visual_target){
                                          LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, cases[c].marker, 0},
                                      NULL, NULL, NULL));
                CHECK(litryn_source_revision(f.source) == 2 &&
                      litryn_editor_view_block_count(f.view) == cases[c].blocks);
                litryn_editor_view_block block;
                CHECK(litryn_editor_view_block_at(f.view, cases[c].marker, &block) == LITRYN_OK &&
                      block.kind == LITRYN_EDITOR_VIEW_BLOCK_BLANKLINE && block.run_count == 0 &&
                      block.empty_insertion.start == base + cases[c].start &&
                      block.has_whole_origin && block.whole_origin.start == base + cases[c].start &&
                      block.whole_origin.length == 12);
                litryn_authored_node_info node;
                CHECK(litryn_authored_result_node(f.authored, block.owner, &node) == LITRYN_OK &&
                      node.child_count == 0 && node.issue_count == 0);
                litryn_authored_text_edit_plan_destroy(plan);
                fixture_destroy(&f);
            }
        }
    }
    return true;
}

static bool paragraph_clear_refusals(void)
{
    const struct
    {
        const char *source;
        size_t run, offset;
    } cases[] = {{"e\xcc\x81", 0, 1},
                 {"\\space{}\xcc\x81", 0, 1},
                 {"X\xff", 0, 1},
                 {"e\xcc", 0, 0},
                 {"\\space(\n-- [kee]\n thin)", 0, 1},
                 {"\\space(\n--kee\nthin)", 0, 1},
                 {"\\format{X}", 0, 1},
                 {"X\n\n--keep\n\nY", 0, 1},
                 {"X\n\n\\call{xx}", 0, 1},
                 {"X\n\n{b}", 0, 1},
                 {"X{b}", 0, 1},
                 {"X\n\n\\lua{return 1}", 0, 1},
                 {"X\n\n\\space(3)", 0, 1},
                 {"\\space{}\xff", 0, 1},
                 {"\\!\xff", 0, 1}};

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, cases[i].run, cases[i].offset},
            NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability edit_capability;
        litryn_editor_action_resolution resolution;
        const litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &edit_capability,
            &resolution, NULL);
        if (strcmp(cases[i].source, "X{b}") == 0)
        {
            CHECK(status == LITRYN_ERROR_INVALID_ARGUMENT && plan == NULL);
            fixture_destroy(&f);
            continue;
        }
        CHECK(status == LITRYN_OK);
        if (disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED)
            fprintf(stderr, "clear refusal %zu accepted\n", i);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              litryn_source_revision(f.source) == 1 &&
              source_equals(&f, cases[i].source, strlen(cases[i].source)));
        fixture_destroy(&f);
    }
    return true;
}

static bool paragraph_clear_validation(void)
{
    action_fixture f;
    CHECK(fixture_build(&f, "X", 1));
    litryn_editor_view_run run;
    litryn_editor_view_block block;
    CHECK(litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK &&
          litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK);
    const litryn_authored_paragraph_text_request valid = {
        .source = f.source,
        .syntax = f.syntax,
        .result = f.authored,
        .source_id = {SOURCE_ID},
        .expected_revision = 1,
        .expected_length = 1,
        .paragraph = block.owner,
        .text = run.text,
        .selection = {0, 1, LITRYN_AUTHORED_EDIT_BEFORE_NEXT, LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS}};
    for (size_t i = 0; i < 7; ++i)
    {
        litryn_authored_paragraph_text_request request = valid;
        if (i == 0)
            request.replacement_length = 1;
        if (i == 1)
            request.replacement = "X";
        if (i == 2)
            request.selection.start_affinity = (litryn_authored_edit_affinity)99;
        if (i == 3)
            request.selection.end_affinity = (litryn_authored_edit_affinity)-1;
        if (i == 4)
            request.selection.length = SIZE_MAX;
        if (i == 5)
            request.expected_revision = 0;
        if (i == 6)
            request.source_id.value += 1;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_authored_edit_capability capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_authored_edit_measurement work;
        litryn_authored_edit_measurement sentinel;
        memset(&work, 0x73, sizeof(work));
        memcpy(&sentinel, &work, sizeof(work));
        test_allocator_state state = {0};
        CHECK(litryn_authored_paragraph_clear_stage(test_allocator_make(&state), &request, &plan,
                                                    &disposition, &capability, &work) ==
              (i == 5 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&work, &sentinel, sizeof(work)) == 0 && state.attempts == 0);
    }
    action_fixture other;
    CHECK(fixture_build(&other, "X", 1));
    for (size_t i = 0; i < 5; ++i)
    {
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        if (i == 0)
            request.source = other.source;
        if (i == 1)
            request.result = other.authored;
        if (i == 2)
            request.view = other.view;
        if (i == 3)
            request.source_id.value += 1;
        if (i == 4)
            request.expected_revision = 0;
        litryn_authored_text_edit_plan *plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
        litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
        litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK;
        litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_resolution saved_resolution;
        litryn_editor_action_measurement work;
        litryn_editor_action_measurement saved_work;
        memset(&resolution, 0x41, sizeof(resolution));
        memcpy(&saved_resolution, &resolution, sizeof(resolution));
        memset(&work, 0x42, sizeof(work));
        memcpy(&saved_work, &work, sizeof(work));
        litryn_result status = litryn_editor_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &edit_capability,
            &resolution, &work);
        CHECK(status == (i == 4 ? LITRYN_ERROR_REVISION_MISMATCH : LITRYN_ERROR_INVALID_ARGUMENT));
        CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
              disposition == LITRYN_AUTHORED_EDIT_NOOP &&
              capability == LITRYN_EDITOR_ACTION_UNSUPPORTED_BLOCK &&
              edit_capability == LITRYN_AUTHORED_EDIT_UNSUPPORTED_BODY &&
              memcmp(&resolution, &saved_resolution, sizeof(resolution)) == 0 &&
              memcmp(&work, &saved_work, sizeof(work)) == 0);
    }
    fixture_destroy(&other);
    fixture_destroy(&f);
    return true;
}

static bool paragraph_clear_lifetime(void)
{
    const char *before = "A\r\n\r\n\\space{}\xcc\x81\r\n\r\nB";
    const char *after = "A\r\n\r\n\\blankline{}\r\n\r\nB";
    for (size_t split = 1; split < strlen(before); ++split)
    {
        action_fixture f;
        CHECK(fixture_build(&f, before, strlen(before)));
        litryn_editor_view_destroy(f.view);
        f.view = NULL;
        litryn_authored_sidecar_destroy(f.sidecar);
        f.sidecar = NULL;
        litryn_authored_result_destroy(f.authored);
        f.authored = NULL;
        const litryn_source_edit temporary = {split, 1, "!", 1};
        const litryn_source_edit restore = {split, strlen(before) - split, before + split,
                                            strlen(before) - split};
        CHECK(litryn_source_apply(f.source, 1, &temporary, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &restore, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(f.tokens, f.source, 3) == LITRYN_OK &&
              litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK);
        CHECK(litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK &&
              fixture_make_view(&f));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 2, 2}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        test_allocator_state allocation = {0};
        CHECK(create_plan(test_allocator_make(&allocation), &request, &plan, &resolution, &work));
        size_t attempts = allocation.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        for (size_t fail = 1; split == 1 && fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
            litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
            litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_editor_action_resolution saved_resolution;
            memcpy(&saved_resolution, &resolution, sizeof(resolution));
            litryn_editor_action_measurement saved_work;
            memcpy(&saved_work, &work, sizeof(work));
            CHECK(litryn_editor_action_plan_create(
                      test_allocator_make(&state), &request, &plan, &disposition, &capability,
                      &edit_capability, &resolution, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_EDITOR_ACTION_CAPABLE &&
                  edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  memcmp(&saved_resolution, &resolution, sizeof(resolution)) == 0 &&
                  memcmp(&saved_work, &work, sizeof(work)) == 0 && state.live_count == 0 &&
                  state.allocations == state.deallocations);
        }
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        litryn_source *other = NULL;
        CHECK(litryn_source_create(litryn_allocator_system(), before, strlen(before), &other) ==
                  LITRYN_OK &&
              litryn_source_apply(other, 1, &temporary, 1) == LITRYN_OK &&
              litryn_source_apply(other, 2, &restore, 1) == LITRYN_OK);
        bool untouched = true;
        CHECK(litryn_authored_text_edit_plan_apply(plan, other, &untouched) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              untouched && litryn_source_revision(other) == 3);
        litryn_source_destroy(other);
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        if (split % 2 == 0)
        {
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0}, NULL, NULL,
                NULL));
        }
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed);
            unsigned char bytes[22];
            CHECK(litryn_source_copy(source, 4, 0, 22, bytes) == LITRYN_OK &&
                  memcmp(bytes, after, 22) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool paragraph_clear_work(void)
{
    const size_t owners[] = {0, 10, 1000};
    for (size_t n = 0; n < COUNT(owners); ++n)
    {
        size_t length = owners[n] * 7 + 1;
        char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        for (size_t i = 0; i < owners[n]; ++i)
            memcpy(bytes + i * 7, "Other\n\n", 7);
        bytes[length - 1] = 'X';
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
                                                            &preparation) == LITRYN_OK &&
                      prepared != NULL);
                litryn_editor_view_destroy(f.view);
                f.view = prepared;
            }
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, owners[n], 1}, NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            CHECK(work.caret_maps_built == 0 && work.deletion.original.bytes_decoded == 1 &&
                  work.deletion.surviving.bytes_decoded == 0 &&
                  work.authored_edit.authored_records_inspected +
                          work.deletion_ownership.authored_records_inspected <
                      100 &&
                  work.authored_edit.context_bytes_inspected +
                          work.deletion_ownership.context_bytes_inspected <
                      128);
            printf("paragraph clear storage=%s owners=%zu records=%zu context=%zu decoded=%zu "
                   "survivor=%zu allocations=%zu query_directories=%zu query_pages=%zu\n",
                   persistent ? "persistent" : "flat", owners[n],
                   work.authored_edit.authored_records_inspected +
                       work.deletion_ownership.authored_records_inspected,
                   work.authored_edit.context_bytes_inspected +
                       work.deletion_ownership.context_bytes_inspected,
                   work.deletion.original.bytes_decoded, work.deletion.surviving.bytes_decoded,
                   work.authored_edit.allocation_calls + work.deletion_ownership.allocation_calls,
                   work.caret_query.record_directory_nodes, work.caret_query.record_page_owners);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    const size_t marks[] = {1, 100, 10000};
    for (size_t n = 0; n < COUNT(marks); ++n)
    {
        size_t length = 1 + marks[n] * 2;
        unsigned char *bytes = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&bytes) == LITRYN_OK);
        bytes[0] = 'e';
        for (size_t i = 1; i < length; i += 2)
        {
            bytes[i] = 0xcc;
            bytes[i + 1] = 0x81;
        }
        action_fixture f;
        CHECK(fixture_build(&f, bytes, length));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, length}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(work.deletion.original.bytes_decoded == length &&
              work.deletion.original.scalars_emitted == marks[n] + 1 &&
              work.deletion.surviving.bytes_decoded == 0 &&
              work.deletion.text_buffer_bytes_copied == 0 && work.deletion.allocation_calls == 0 &&
              work.authored_edit.source_bytes_copied < 128);
        printf("paragraph clear marks=%zu query_bytes=%zu decoded=%zu survivor=%zu "
               "planner_copies=%zu allocations=%zu\n",
               marks[n], work.caret_query.literal_bytes_inspected,
               work.deletion.original.bytes_decoded, work.deletion.surviving.bytes_decoded,
               work.authored_edit.source_bytes_copied, work.authored_edit.allocation_calls);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
        litryn_deallocate(litryn_allocator_system(), bytes, length, 1);
    }
    return true;
}

static bool paragraph_transition_immutable(bool removal, bool text_edge)
{
    action_fixture f;
    action_fixture frozen;
    const char *before = removal ? "A\n\n\\blankline{}\n\nB" : "A\n\nX\n\nB";
    const char *after = removal ? "A\n\nB" : "A\n\n\\blankline{}\n\nB";
    CHECK(fixture_build(&f, before, strlen(before)) &&
          fixture_build(&frozen, before, strlen(before)));
    litryn_editor_action_request request = insert_request(
        &f,
        (litryn_editor_visual_target){removal && !text_edge ? LITRYN_EDITOR_VISUAL_EMPTY_BLOCK
                                                            : LITRYN_EDITOR_VISUAL_RUN,
                                      text_edge ? 0u : 1u, removal && !text_edge ? 0u : 1u},
        NULL, 0);
    request.kind =
        removal ? LITRYN_EDITOR_ACTION_DELETE_FORWARD : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
    litryn_authored_text_edit_plan *plan = NULL;
    litryn_editor_action_resolution resolution;
    litryn_editor_action_measurement work;
    CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
    CHECK(immutable_transition(&f, &frozen, plan, after));
    litryn_authored_text_edit_plan_destroy(plan);
    fixture_destroy(&f);
    fixture_destroy(&frozen);
    return true;
}
