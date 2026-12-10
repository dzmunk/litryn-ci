static bool paragraph_join_source_safety(void)
{
    const char *digits[] = {"1", "123", "1234567890123456789012345678901234"};
    const char *separators[] = {"\n\n", "\r\n\r\n", "\r\r", "  \n \n\n  "};
    for (size_t body = 0; body < 2; ++body)
        for (size_t bom = 0; bom < 2; ++bom)
            for (size_t number = 0; number < COUNT(digits); ++number)
                for (size_t line = 0; line < COUNT(separators); ++line)
                    for (size_t backward = 0; backward < 2; ++backward)
                    {
                        char before[160];
                        char after[160];
                        char logical[80];
                        char prefix[32];
                        snprintf(prefix, sizeof(prefix), "%s%s", bom ? "\xef\xbb\xbf" : "",
                                 body ? "\\document\n\n" : "");
                        snprintf(before, sizeof(before), "%s%s%s. item%s", prefix, digits[number],
                                 separators[line], body ? "\n " : "");
                        snprintf(after, sizeof(after), "%s%s. item%s", prefix, digits[number],
                                 body ? "\n " : "");
                        snprintf(logical, sizeof(logical), "%s. item", digits[number]);
                        const size_t post = strlen(prefix) + strlen(digits[number]);
                        action_fixture f;
                        CHECK(fixture_build(&f, before, strlen(before)));
                        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0 &&
                              litryn_editor_view_block_count(f.view) == 2);
                        litryn_editor_view_block block;
                        CHECK(litryn_editor_view_block_at(f.view, backward ? 1 : 0, &block) ==
                                  LITRYN_OK &&
                              block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH);
                        litryn_editor_action_request r = insert_request(
                            &f,
                            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, block.first_run,
                                                          backward ? 0 : strlen(digits[number])},
                            NULL, 0);
                        r.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                          : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
                        litryn_authored_text_edit_plan *plan = NULL;
                        litryn_editor_action_resolution resolution;
                        litryn_editor_action_measurement work;
                        CHECK(
                            create_plan(litryn_allocator_system(), &r, &plan, &resolution, &work));
                        const expected_edit expected = {post, strlen(separators[line]), "", 0};
                        CHECK(expect_edits(plan, &expected, 1));
                        litryn_authored_edit_caret caret;
                        CHECK(litryn_authored_text_edit_plan_caret(plan, &caret) == LITRYN_OK &&
                              caret.position == post &&
                              caret.affinity == LITRYN_AUTHORED_EDIT_AFTER_PREVIOUS);
                        CHECK(work.join_boundary.bytes_decoded == strlen(digits[number]) + 6);
                        CHECK(apply_roundtrip(
                            &f, plan, after, strlen(after),
                            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0,
                                                          strlen(digits[number])},
                            NULL, NULL, NULL));
                        CHECK(litryn_syntax_tree_diagnostic_count(f.syntax) == 0 &&
                              litryn_editor_view_block_count(f.view) == 1 &&
                              block_text_equals(&f, 0, logical));
                        CHECK(litryn_editor_view_block_at(f.view, 0, &block) == LITRYN_OK &&
                              block.kind == LITRYN_EDITOR_VIEW_BLOCK_PARAGRAPH);
                        litryn_authored_node_info owner;
                        CHECK(litryn_authored_result_node(f.authored, block.owner, &owner) ==
                                  LITRYN_OK &&
                              owner.kind == LITRYN_AUTHORED_PARAGRAPH);
                        litryn_authored_text_edit_plan_destroy(plan);
                        fixture_destroy(&f);
                    }
    /* Detached join plans survive source splitting and same-revision compaction. */
    const char before[] = "123\r\n\r\n. item";
    const char after[] = "123. item";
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
              litryn_syntax_tree_parse(f.syntax, f.source, f.tokens, 3) == LITRYN_OK &&
              litryn_authored_update_initialize(litryn_allocator_system(), f.source, f.syntax,
                                                (litryn_source_id){SOURCE_ID}, &f.authored,
                                                &f.sidecar, NULL) == LITRYN_OK &&
              fixture_make_view(&f));
        litryn_editor_action_request r = insert_request(
            &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 0}, NULL, 0);
        r.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_editor_action_resolution resolution;
        litryn_editor_action_measurement work;
        CHECK(create_plan(litryn_allocator_system(), &r, &plan, &resolution, &work));
        CHECK(litryn_source_compact(f.source, 3) == LITRYN_OK);
        if (split % 2 == 0)
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 3},
                                  NULL, NULL, NULL));
        else
        {
            litryn_source *source = f.source;
            f.source = NULL;
            fixture_destroy(&f);
            bool changed;
            CHECK(litryn_authored_text_edit_plan_apply(plan, source, &changed) == LITRYN_OK &&
                  changed);
            char bytes[sizeof(after)];
            CHECK(litryn_source_copy(source, 4, 0, strlen(after), bytes) == LITRYN_OK &&
                  memcmp(bytes, after, strlen(after)) == 0);
            litryn_source_destroy(source);
        }
        litryn_authored_text_edit_plan_destroy(plan);
        fixture_destroy(&f);
    }
    return true;
}

static bool paragraph_join_action(void)
{
    CHECK(paragraph_join_source_safety());
    for (size_t sample = 0; sample < 2; ++sample)
    {
        const char *before = sample ? "12\r\n\r\n. item" : "\\strong{ab }\r\n\r\n\\emph{ cd}";
        const char *after = sample ? "12. item" : "\\strong{ab}\\emph{cd}";
        for (size_t backward = 0; backward < 2; ++backward)
        {
            action_fixture f;
            CHECK(fixture_build(&f, before, strlen(before)));
            litryn_editor_action_request request = insert_request(
                &f,
                (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, backward ? 1u : 0u,
                                              backward ? 0u : 2u},
                NULL, 0);
            request.kind = backward ? LITRYN_EDITOR_ACTION_DELETE_BACKWARD
                                    : LITRYN_EDITOR_ACTION_DELETE_FORWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability authored;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            test_allocator_state allocation = {0};
            CHECK(litryn_editor_action_plan_create(test_allocator_make(&allocation), &request,
                                                   &plan, &disposition, &capability, &authored,
                                                   &resolution, &work) == LITRYN_OK &&
                  plan);
            const size_t attempts = allocation.attempts;
            litryn_authored_text_edit_plan_destroy(plan);
            CHECK(allocation.live_count == 0);
            for (size_t fail = 1; fail <= attempts; ++fail)
            {
                test_allocator_state state = {.fail_on_attempt = fail};
                plan = (litryn_authored_text_edit_plan *)(uintptr_t)1;
                disposition = LITRYN_AUTHORED_EDIT_NOOP;
                litryn_editor_action_measurement saved = work;
                CHECK(litryn_editor_action_plan_create(
                          test_allocator_make(&state), &request, &plan, &disposition, &capability,
                          &authored, &resolution, &work) == LITRYN_ERROR_OUT_OF_MEMORY);
                CHECK(plan == (litryn_authored_text_edit_plan *)(uintptr_t)1 &&
                      disposition == LITRYN_AUTHORED_EDIT_NOOP &&
                      memcmp(&saved, &work, sizeof(work)) == 0 && state.live_count == 0 &&
                      state.allocations == state.deallocations);
            }
            CHECK(litryn_source_compact(f.source, 1) == LITRYN_OK);
            CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                   &disposition, &capability, &authored,
                                                   &resolution, &work) == LITRYN_OK &&
                  plan);
            CHECK(apply_roundtrip(&f, plan, after, strlen(after),
                                  (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, 2},
                                  NULL, NULL, NULL));
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
        }
    }
    const char *refused[] = {("a\n\n\xcc\x81"
                              "b"),
                             "🇦\n\n🇧",
                             "a\n\nb\xff",
                             "a\n\n{b}",
                             "a\n\n\\format{b}",
                             "a\n\n\\strong{b",
                             "a\n\n\\call{xx}",
                             "a\n\n-- barrier\n\nb",
                             "a\n\n\\strong(\n-- [kee]\n){b}",

                             "a-\n\n-b"};
    for (size_t i = 0; i < COUNT(refused); ++i)
    {
        action_fixture f;
        CHECK(fixture_build(&f, refused[i], strlen(refused[i])));
        litryn_editor_view_run run;
        CHECK(litryn_editor_view_run_at(f.view, 0, &run) == LITRYN_OK);
        litryn_editor_action_request request = insert_request(
            &f,
            (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 0, run.fragment.origin.length},
            NULL, 0);
        request.kind = LITRYN_EDITOR_ACTION_DELETE_FORWARD;
        litryn_authored_text_edit_plan *plan = NULL;
        litryn_authored_edit_disposition disposition;
        litryn_editor_action_capability capability;
        litryn_authored_edit_capability authored;
        litryn_editor_action_resolution resolution;
        CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                               &disposition, &capability, &authored, &resolution,
                                               NULL) == LITRYN_OK);
        CHECK(plan == NULL && disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED &&
              source_equals(&f, refused[i], strlen(refused[i])));
        fixture_destroy(&f);
    }
    const size_t owners[] = {0, 100, 1000};
    litryn_editor_action_measurement base = {0};
    for (size_t sample = 0; sample < 2; ++sample)
        for (size_t n = 0; n < 3; ++n)
        {
            const char *start = sample ? "123\n\n. item" : "\\strong{ab}\n\n\\emph{cd}";
            const size_t length = strlen(start) + 6 * owners[n];
            char *source = malloc(length + 1);
            CHECK(source);
            memcpy(source, start, strlen(start));
            for (size_t j = 0; j < owners[n]; ++j)
                memcpy(source + strlen(start) + 6 * j, "\n\nTail", 6);
            source[length] = 0;
            action_fixture f;
            CHECK(fixture_build(&f, source, length));
            litryn_editor_action_request request = insert_request(
                &f, (litryn_editor_visual_target){LITRYN_EDITOR_VISUAL_RUN, 1, 0}, NULL, 0);
            request.kind = LITRYN_EDITOR_ACTION_DELETE_BACKWARD;
            litryn_authored_text_edit_plan *plan = NULL;
            litryn_authored_edit_disposition disposition;
            litryn_editor_action_capability capability;
            litryn_authored_edit_capability authored;
            litryn_editor_action_resolution resolution;
            litryn_editor_action_measurement work;
            CHECK(litryn_editor_action_plan_create(litryn_allocator_system(), &request, &plan,
                                                   &disposition, &capability, &authored,
                                                   &resolution, &work) == LITRYN_OK &&
                  plan);
            printf("join case=%zu owners=%zu original=%zu joined=%zu contexts=%zu events=%zu "
                   "copied=%zu inspected=%zu "
                   "allocations=%zu payload=%zu edits=%zu\n",
                   sample, owners[n], work.deletion.original.bytes_decoded,
                   work.join_boundary.bytes_decoded, work.authored_edit.profile_contexts_inspected,
                   work.authored_edit.profile_events_inspected,
                   work.authored_edit.source_bytes_copied,
                   work.authored_edit.context_bytes_inspected, work.authored_edit.allocation_calls,
                   work.authored_edit.emitted_insert_bytes, work.authored_edit.emitted_edit_count);
            if (n == 0)
                base = work;
            CHECK(work.join_boundary.bytes_decoded == base.join_boundary.bytes_decoded &&
                  work.authored_edit.profile_events_inspected ==
                      base.authored_edit.profile_events_inspected &&
                  work.authored_edit.source_bytes_copied == base.authored_edit.source_bytes_copied);
            litryn_authored_text_edit_plan_destroy(plan);
            fixture_destroy(&f);
            free(source);
        }
    return true;
}
