/* Independent local-boundary sources and target roles, including the exact demo sentence. */
static bool marker_cleanup_cases(void)
{
    const struct
    {
        const char *before, *after;
        litryn_editor_visual_target_kind target_kind;
        size_t target, offset;
        bool forward;
        litryn_authored_edit_post_kind post_kind;
        size_t post, run, display;
    } cases[] = {
        {"Hello\n\n\\blankline{}\n\n", "Hello", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 5, 0, 5},
        {"\n\n\\blankline{}\n\nB", "B", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0, true,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 0, 0, 0},
        {"\n\n\\blankline{}\n\nB", "\n\nB", LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 2, 0, true,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, 2, 0, 0},
        {"\n\n\\blankline{}\n\n", "", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0, false,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, 0, 0, 0},
        {"\t\n\n\\blankline{}\t\n", "", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0, true,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, 0, 0, 0},
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 1, 0, 1},
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, true,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 3, 1, 0},
        {"A\n\n\\blankline{}\n\nB", "A\n\nB", LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 17, 0, false,
         LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, 3, 0, 0},
        {"A\n\n\\blankline{}\n\n\\blankline{}\n\nB", "A\\blankline{}\n\nB",
         LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false, LITRYN_AUTHORED_EDIT_POST_TEXT, 1, 0, 1},
        {"  A  \n\t\n\\blankline{}\n\t\n  B", "  A  \n\n  B", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1,
         0, true, LITRYN_AUTHORED_EDIT_POST_TEXT, 9, 1, 0},
        {"A\\newline{}  \n\n\\blankline{}\n\nB", "A\\newline{}  \n\nB",
         LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false, LITRYN_AUTHORED_EDIT_POST_TEXT, 11, 1, 1},
        {"Hello \\strong{Litryn} — café λ 😀 *.\n\n\\blankline{}\n\n",
         "Hello \\strong{Litryn} — café λ 😀 *.\n\n", LITRYN_EDITOR_VISUAL_PARAGRAPH_START, 58, 0,
         false, LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START, 44, 0, 0},
        {"Hello \\strong{Litryn} — café λ 😀 *.\n\n\\blankline{}\n\n",
         "Hello \\strong{Litryn} — café λ 😀 *.", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 42, 2, 21},
        {"Hello \\strong{Litryn} — café λ 😀 *.\n\n\\blankline{}\n\nB",
         "Hello \\strong{Litryn} — café λ 😀 *.\n\nB", LITRYN_EDITOR_VISUAL_RUN, 2, 21, true,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 42, 2, 21},
        {"A\n\n\\blankline{}\n\nHello \\strong{Litryn} — café λ 😀 *.",
         "A\n\nHello \\strong{Litryn} — café λ 😀 *.", LITRYN_EDITOR_VISUAL_RUN, 1, 0, false,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 3, 1, 0},
        {"\\strong{\\emph{A}}\n\n\\blankline{}\n\n\\strong{B}",
         "\\strong{\\emph{A}}\n\n\\strong{B}", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 15, 0, 1},
        {"\\strong{\\emph{A}}\n\n\\blankline{}\n\n\\strong{B}",
         "\\strong{\\emph{A}}\n\n\\strong{B}", LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, true,
         LITRYN_AUTHORED_EDIT_POST_TEXT, 27, 1, 0},
        {"\\strong{\\emph{A}}\n\n\\blankline{}", "\\strong{\\emph{A}}", LITRYN_EDITOR_VISUAL_RUN, 0,
         1, true, LITRYN_AUTHORED_EDIT_POST_TEXT, 15, 0, 1},
        {"\\blankline{}\n\n\\strong{\\emph{B}}", "\\strong{\\emph{B}}", LITRYN_EDITOR_VISUAL_RUN, 0,
         0, false, LITRYN_AUTHORED_EDIT_POST_TEXT, 14, 0, 0},
        {"\\strong{a}\\emph{́}\n\n\\blankline{}", "\\strong{a}\\emph{́}",
         LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0, false, LITRYN_AUTHORED_EDIT_POST_TEXT, 18, 1, 2},
    };

    for (size_t body = 0; body < 2; ++body)
    {
        for (size_t i = 0; i < COUNT(cases); ++i)
        {
            char before[512];
            char after[512];
            const size_t base = body ? 10u : 0u;
            snprintf(before, sizeof(before), "%s%s%s", body ? "\\document\n" : "", cases[i].before,
                     body ? "" : "");
            snprintf(after, sizeof(after), "%s%s%s", body ? "\\document\n" : "", cases[i].after,
                     body ? "" : "");
            const size_t retained_gap = body && (i == 1 || i == 3) ? 2u : body && i == 4 ? 3u : 0u;
            const size_t expected_post = base + cases[i].post + retained_gap;
            if (retained_gap != 0)
                snprintf(after, sizeof(after), "\\document\n%.*s%s", (int)retained_gap,
                         cases[i].before, cases[i].after);
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){
                    cases[i].target_kind,
                    cases[i].target +
                        (cases[i].target_kind == LITRYN_EDITOR_VISUAL_PARAGRAPH_START ? base : 0),
                    cases[i].offset},
                NULL, 0);
            request.kind = cases[i].forward ? LITRYN_EDITOR_ACTION_DELETE_FORWARD
                                            : LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
            litryn_authored_edit_post_selection post;
            CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK);
            CHECK(post.kind == cases[i].post_kind && post.start == expected_post);
            CHECK(apply_roundtrip(
                &f, plan, after, strlen(after),
                (litryn_editor_visual_target){
                    cases[i].post_kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START
                        ? LITRYN_EDITOR_VISUAL_PARAGRAPH_START
                        : LITRYN_EDITOR_VISUAL_RUN,
                    cases[i].post_kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START ? expected_post
                                                                                    : cases[i].run,
                    cases[i].display},
                NULL, NULL, NULL));
            if (i == 12)
            {
                litryn_editor_view_run marked;
                CHECK(block_text_equals(&f, 0, "Hello Litryn — café λ 😀 *.") &&
                      litryn_editor_view_run_at(f.view, 1, &marked) == LITRYN_OK &&
                      marked.fragment.origin.start == base + 14 &&
                      marked.fragment.origin.length == 6 &&
                      marked.strong.value == LITRYN_AUTHORED_PROFILE_MARK_TRUE &&
                      marked.strong.has_supplier && marked.strong.origin.start == base + 6 &&
                      marked.strong.origin.length == 15 &&
                      marked.emphasis.value == LITRYN_AUTHORED_PROFILE_MARK_UNSPECIFIED);
            }
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    return true;
}

static bool marker_cleanup_projection_lifetime(void)
{
    const char *before = "\\strong{A}\r\n\r\n\\blankline{}\r\n\r\n\\emph{B}";
    const char *after = "\\strong{A}\n\n\\emph{B}";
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
        const litryn_source_edit restore = {split, 1, before + split, 1};
        CHECK(litryn_source_apply(f.source, 1, &temporary, 1) == LITRYN_OK &&
              litryn_source_apply(f.source, 2, &restore, 1) == LITRYN_OK &&
              litryn_token_stream_lex(f.tokens, f.source, 3) == LITRYN_OK &&
              litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK &&
              litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK &&
              fixture_make_view(&f));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        test_allocator_state allocation = {0};
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(test_allocator_make(&allocation), &request, &plan, &resolution, &work));
        const size_t attempts = allocation.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocation.live_count == 0 && allocation.allocations == allocation.deallocations);
        for (size_t fail = 1; split == 1 && fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            litryn_authored_edit_disposition disposition = LITRYN_AUTHORED_EDIT_NOOP;
            litryn_editor_action_capability capability = LITRYN_EDITOR_ACTION_CAPABLE;
            litryn_authored_edit_capability edit_capability = LITRYN_AUTHORED_EDIT_CAPABLE;
            litryn_editor_action_resolution old_resolution;
            litryn_editor_action_measurement old_work;
            memcpy(&old_resolution, &resolution, sizeof(resolution));
            memcpy(&old_work, &work, sizeof(work));
            CHECK(litryn_editor_action_plan_create(
                      test_allocator_make(&state), &request, &plan, &disposition, &capability,
                      &edit_capability, &resolution, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                  capability == LITRYN_EDITOR_ACTION_CAPABLE &&
                  edit_capability == LITRYN_AUTHORED_EDIT_CAPABLE &&
                  memcmp(&old_resolution, &resolution, sizeof(resolution)) == 0 &&
                  memcmp(&old_work, &work, sizeof(work)) == 0 && state.live_count == 0 &&
                  state.allocations == state.deallocations &&
                  source_equals(&f, before, strlen(before)));
        }
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        if (split % 2 == 0)
        {
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1},
                                  NULL, NULL, NULL));
        }
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            unsigned char bytes[64];
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed && litryn_source_length(source) == strlen(after) &&
                  litryn_source_copy(source, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

/* Separator inspection, neighboring Unicode validation and lookup are separate. */
static bool marker_cleanup_work(void)
{
    const size_t widths[] = {2, 64, 10000};
    size_t allocations = 0;
    for (size_t w = 0; w < COUNT(widths); ++w)
    {
        const size_t width = widths[w];
        const size_t head = sizeof("\\emph{A}") - 1;
        const size_t length = head + 16 + 2 * width;
        char *before = NULL;
        CHECK(litryn_allocate(litryn_allocator_system(), length, 1, (void **)&before) == LITRYN_OK);
        memcpy(before, "\\emph{A}", head);
        memset(before + head, '\n', width);
        memcpy(before + head + width, "\\blankline{}", 12);
        memset(before + head + 12 + width, '\n', width);
        memcpy(before + head + 12 + 2 * width, "B\n\nC", 4);
        action_fixture f;
        CHECK(fixture_build(&f, before, length));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 1, 0}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        const expected_edit edit = {head, 2 * width + 12, "\n\n", 2};
        CHECK(expect_edits(plan, &edit, 1));
        CHECK(work.correction_boundaries[0].bytes_decoded == 1 &&
              work.correction_boundaries[1].bytes_decoded == 1 &&
              work.authored_edit.context_bytes_inspected < 4 * width + 128 &&
              work.caret_maps_built == 0);
        if (w == 0)
            allocations = work.authored_edit.allocated_bytes;
        CHECK(work.authored_edit.allocated_bytes == allocations);
        printf("cleanup separator_bytes=%zu context=%zu neighbor_decoded=%zu/%zu records=%zu "
               "allocated=%zu\n",
               2 * width, work.authored_edit.context_bytes_inspected,
               work.correction_boundaries[0].bytes_decoded,
               work.correction_boundaries[1].bytes_decoded,
               work.authored_edit.authored_records_inspected, allocations);
        CHECK(apply_roundtrip(&f, plan, "\\emph{A}\n\nB\n\nC", 14,
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 1}, NULL,
                              NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
        litryn_deallocate(litryn_allocator_system(), before, length, 1);
    }
    return true;
}

static bool marker_cleanup_shells(void)
{
    const struct
    {
        const char *before, *after;
        size_t start, removed;
    } cases[] = {
        {"\xef\xbb\xbf\n\n\\blankline{}\n\n", "\xef\xbb\xbf", 3, 16},
        {"-- pre\n\\document  \r\n\r\n\\blankline{}\r\n\r\n", "-- pre\n\\document  \r\n\r\n", 22,
         16},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].before, strlen(cases[i].before)));
        litryn_editor_action_request request = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_EMPTY_BLOCK, 0, 0}, NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &request, &plan, &resolution, &work));
        const expected_edit edit = {cases[i].start, cases[i].removed, "", 0};
        CHECK(expect_edits(plan, &edit, 1));
        CHECK(apply_roundtrip(
            &f, plan, cases[i].after, strlen(cases[i].after),
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_PARAGRAPH_START, cases[i].start, 0},
            NULL, NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}
