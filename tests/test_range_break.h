static bool range_paragraph_break_actions(void)
{
    const struct
    {
        const char *source, *after;
        size_t first, start, last, end, post;
    } cases[] = {
        {"abXXcd", "ab\n\ncd", 0, 2, 0, 4, 4},
        {"\\strong{abXXcd}", "\\strong{ab}\n\n\\strong{cd}", 0, 2, 0, 4, 21},
        {"a\\strong{bc}\\emph{de}f", "a\\strong{b}\n\n\\emph{e}f", 1, 1, 2, 1, 19},
        {"\\strong{abXXcd}", "\\strong{ab}\n\n\\strong{cd}", 0, 2, 0, 4, 21},
        {"\\emph{abXXcd}", "\\emph{ab}\n\n\\emph{cd}", 0, 2, 0, 4, 17},
        {"a🇦XX🇧b", "a🇦\n\n🇧b", 0, 5, 0, 7, 7},
        {"a\\space{}XX\\*b", "a\\space{}\n\n\\*b", 2, 0, 2, 2, 11},
    };

    const expected_edit edits[] = {
        {2, 2, "\n\n", 2},          {10, 2, "}\n\n\\strong{", 11},
        {10, 9, "}\n\n\\emph{", 9}, {10, 2, "}\n\n\\strong{", 11},
        {8, 2, "}\n\n\\emph{", 9},  {5, 2, "\n\n", 2},
        {9, 2, "\n\n", 2},
    };

    for (size_t i = 0; i < COUNT(cases); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, cases[i].source, strlen(cases[i].source)));
        litryn_editor_range_action_request request =
            deletion_range_request(&f, cases[i].first, cases[i].start, cases[i].last, cases[i].end);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        litryn_editor_range_action_measurement work;
        test_allocator_state allocation = {0};
        CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&allocation), &request,
                                                     &plan, &disposition, &capability, &range,
                                                     &work) == LITRYN_OK &&
              plan);
        const size_t attempts = allocation.attempts;
        litryn_authored_text_edit_plan_destroy(plan);
        CHECK(allocation.live_count == 0);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            test_allocator_state state = {.fail_on_attempt = fail};
            plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
            disposition = LITRYN_AUTHORED_EDIT_NOOP;
            const litryn_editor_range_action_measurement saved = work;
            const litryn_editor_selection_range saved_range = range;
            CHECK(litryn_editor_range_action_plan_create(test_allocator_make(&state), &request,
                                                         &plan, &disposition, &capability, &range,
                                                         &work) == LITRYN_ERROR_OUT_OF_MEMORY);
            CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                  disposition == LITRYN_AUTHORED_EDIT_NOOP && state.live_count == 0 &&
                  state.allocations == state.deallocations &&
                  memcmp(&saved, &work, sizeof(work)) == 0 &&
                  memcmp(&saved_range, &range, sizeof(range)) == 0);
        }
        CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     &work) == LITRYN_OK &&
              plan);
        CHECK(disposition == LITRYN_AUTHORED_EDIT_PREPARED &&
              capability == LITRYN_AUTHORED_EDIT_CAPABLE);
        CHECK(expect_edits(plan, &edits[i], 1));
        litryn_authored_edit_post_selection post;
        CHECK(litryn_authored_text_edit_plan_post_selection(plan, &post) == LITRYN_OK &&
              post.start == cases[i].post && post.length == 0 &&
              post.start_affinity == LITRYN_AUTHORED_EDIT_BEFORE_NEXT);
        printf("range break case=%zu original=%zu contexts=%zu events=%zu copied=%zu payload=%zu "
               "edits=%zu allocations=%zu\n",
               i, work.paragraph_break_boundaries.bytes_decoded,
               work.paragraph_break_ownership.profile_contexts_inspected,
               work.paragraph_break_ownership.profile_events_inspected,
               work.authored_edit.source_bytes_copied, work.authored_edit.emitted_insert_bytes,
               work.authored_edit.emitted_edit_count, work.authored_edit.allocation_calls);
        CHECK(apply_roundtrip(&f, plan, cases[i].after, strlen(cases[i].after),
                              (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN,
                                                            i == 2   ? 2u
                                                            : i == 6 ? 2u
                                                                     : 1u,
                                                            0},
                              NULL, NULL, NULL));
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }

    const struct
    {
        const char *source;
        size_t first, start, last, end;
    } refused[] = {{"ae\xcc\x81z", 0, 1, 0, 2},
                   {"e\\strong{\xcc\x81z}", 1, 0, 1, 2},
                   {"a👩‍💻b", 0, 1, 0, 5},
                   {"aXXb\xff", 0, 1, 0, 3},
                   {"a\\space(\n-- [kee]\n thin)b", 0, 0, 2, 1},
                   {"ab\n\n-- [ keep ] \n\ncd", 0, 1, 1, 1},
                   {"a\\newline{}b", 0, 0, 2, 1}};

    for (size_t i = 0; i < COUNT(refused); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, refused[i].source, strlen(refused[i].source)));
        litryn_editor_range_action_request request = deletion_range_request(
            &f, refused[i].first, refused[i].start, refused[i].last, refused[i].end);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        const litryn_result status = litryn_editor_range_action_plan_create(
            litryn_allocator_system(), &request, &plan, &disposition, &capability, &range, NULL);
        if (status != LITRYN_OK || plan != NULL ||
            (status == LITRYN_OK && disposition != LITRYN_AUTHORED_EDIT_UNSUPPORTED))
            fprintf(stderr, "range break refusal %zu status=%d disposition=%d capability=%d\n", i,
                    status, disposition, capability);
        CHECK(plan == NULL && status == LITRYN_OK &&
              disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED);
        CHECK(source_equals(&f, refused[i].source, strlen(refused[i].source)));
        fixture_destroy(&f);
    }
    /* Former marker bytes are ordinary prose: a digit and a dot may start a paragraph. */
    {
        action_fixture f;
        CHECK(fixture_build(&f, "aXX1. list", 10));
        litryn_editor_range_action_request request = deletion_range_request(&f, 0, 1, 0, 3);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              plan != NULL);
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool range_break_storage(void)
{
    const char before[] = "\\strong{abXXcd}\r\n\r\nTail";
    const char after[] = "\\strong{ab}\n\n\\strong{cd}\r\n\r\nTail";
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
        litryn_editor_range_action_request request = deletion_range_request(&f, 0, 2, 0, 4);
        request.operation = LITRYN_EDITOR_RANGE_ACTION_PARAGRAPH_BREAK;
        request.as.paragraph_break = LITRYN_AUTHORED_EDIT_LINE_LF;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_authored_edit_capability capability;
        litryn_editor_selection_range range;
        CHECK(litryn_editor_range_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                     &disposition, &capability, &range,
                                                     NULL) == LITRYN_OK &&
              plan);
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        if (split % 2 == 0)
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 0},
                                  NULL, NULL, NULL));
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed);
            unsigned char bytes[sizeof(after)];
            CHECK(litryn_source_copy(source, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}
